"""Generate a locked region. No network access from the build step."""

from pathlib import Path
import argparse, time, resource, tempfile, json, traceback
from objects import Store
from model import *
from codec import *
from sources import config, digest


def hazard_coverage(spec):
    """Accept only a fully covered rectangle of locked map responses."""
    from urllib.parse import urlparse, parse_qs

    if "hazardContext" not in spec:
        return None
    areas = []
    for source in spec["inputs"]:
        url = urlparse(source["url"])
        if url.hostname != "api.openstreetmap.org" or url.path != "/api/0.6/map":
            continue
        coords = parse_qs(url.query).get("bbox", [""])[0].split(",")
        if len(coords) == 4:
            areas.append(box(*map(float, coords)))
    target = box(*spec["hazardContext"])
    return target if union(areas).covers(target) else None


def is_marine(t):
    return (
        any(k.startswith("seamark:") for k in t)
        or t.get("maritime") == "yes"
        or t.get("boundary") == "marine_protected_area"
        or any(k in t for k in ["maxheight:marine", "maxheight:boat"])
    )


def prepare(store, geo, view, band, step, hazards=None, context=None):
    grid = list(tiles(view, step))
    rect = union(box(*b) for b in grid).envelope
    window = rect.buffer(context or 0.26).envelope
    metric = project(rect.bounds)
    report = {
        k: Counter()
        for k in [
            "candidateFamilies",
            "families",
            "rejections",
            "mapped",
            "preserved",
            "unknown",
            "excluded",
            "missingMandatory",
            "mappedSource",
            "unmappedPreserved",
        ]
    }
    report.update(candidates=0, retained=0, waterCorrections=[], rejectedNautical=[])

    def reject(key, reason, kinds):
        report["rejections"][reason] += 1
        if kinds and kinds != ["Building"]:
            report["rejectedNautical"].append([key, reason])

    candidates = []
    buildings = []
    waters = []
    islands = []
    channels = []
    for key, t, origin in store.candidates():
        kinds = classify(t)
        if not kinds:
            reject(key, "unrelated", kinds)
            continue
        report["candidates"] += 1
        report["candidateFamilies"].update(kinds)
        try:
            g = store.geometry(key)
        except ValueError as exc:
            reject(key, str(exc), kinds)
            continue
        if g.is_empty or not window.intersects(g):
            reject(key, "outside-context", kinds)
            continue
        if context and kinds == ["Building"] and not is_marine(t):
            buildings.append((key, t, g, origin, kinds))
            continue
        if hazards is not None and HAZARDS.intersection(kinds):
            hazards.append(g)
        if s.get_dimensions(g) == 2:
            if is_water(t):
                # This outer water ring sits inside an inner island, west of the
                # released Venice cell. Validate the complete object before clipping.
                if key == "r3049430" and ["w897157094", "outer"] in origin[3]:
                    if not g.covers(Point(12.1429278, 45.3405371)):
                        raise ValueError("nested lagoon water lost")
                waters.append(g)
                report["waterCorrections"].append([key, origin[:3]])
            elif t.get("place") in ("island", "islet"):
                islands.append(g)
        if t.get("waterway") in ("river", "canal", "tidal_channel", "fairway"):
            channels.append(g)
        candidates.append((key, t, g, origin, kinds))
        if len(candidates) > 125000:
            raise ValueError("split region before generating")
    levels = (
        geo.compose(window, waters, islands, rect.boundary)
        if context
        else geo.compose(window, waters, islands)
    )
    land, sea = levels[-1]
    shore = (
        metric(cut(land.boundary, rect.buffer(0.02)))
        if not land.is_empty
        else LineString()
    )
    s.prepare(shore)
    s.prepare(sea)
    channel_index = s.STRtree(channels)
    if buildings:
        # Batch distances against individual Full shoreline segments. This also
        # avoids the ordinary building load exhausting the nautical-object cap.
        segments = s.get_segments(list(parts(shore, 1)))
        index = s.STRtree(segments)
        for i in range(0, len(buildings), 8192):
            chunk = buildings[i : i + 8192]
            geoms = metric([item[2] for item in chunk])
            near = (
                set(index.query(geoms, predicate="dwithin", distance=band)[0])
                if len(segments)
                else set()
            )
            for j, item in enumerate(chunk):
                if j in near and s.get_dimensions(item[2]) == 2:
                    candidates.append(item)
                else:
                    reject(item[0], "outside-building-band", item[4])
        buildings.clear()
    focus = rect.buffer(0.015 if not context else context)
    records = []
    for key, t, g, origin, kinds in candidates:
        if not g.intersects(focus):
            reject(key, "context-only", kinds)
            continue
        marine = is_marine(t)
        if kinds == ["Building"] and not marine:
            if s.get_dimensions(g) != 2 or (
                not context and not s.dwithin(shore, metric(g), band)
            ):
                reject(key, "outside-building-band", kinds)
                continue
            allowed = {"building", "height", "building:levels", "building:material"}
            report["excluded"].update(
                "building-privacy/" + k for k in t if k not in allowed
            )
            t = {k: v for k, v in t.items() if k in allowed}
        if (
            not marine
            and set(kinds)
            <= {"Bridge", "CableOverhead", "PipelineOverhead", "RestrictedArea"}
            and not sea.intersects(g)
            and not len(channel_index.query(g, predicate="intersects"))
        ):
            reject(key, "no-water-intersection", kinds)
            continue
        if not g.intersects(rect):
            # A neighbouring light can be standalone or attached to a
            # structure. Rank the same component classes on both sides of
            # the edge. scales() counts only one anchor per OSM key.
            reject(key, "context-only", kinds)
            anchor = g.representative_point()
            classes = (
                dict.fromkeys(k for k, _, _ in components(t, kinds))
                if s.get_dimensions(g) == 0
                else kinds[:1]
            )
            for kind in classes:
                records.append(
                    dict(
                        osm=key,
                        id=key + "/context",
                        g=g,
                        anchor=anchor,
                        attrs={},
                        tags=t,
                        **{"class": kind},
                    )
                )
            continue
        report["retained"] += 1
        report["preserved"].update(t.keys())
        report["unknown"].update(
            k + "=" + v
            for k, v in t.items()
            if v in ("unknown", "?", "")
            or (
                k == "seamark:type"
                and v not in MARKS
                and v not in ("light", "light_major", "light_minor")
            )
        )
        anchor = (
            g.representative_point()
            if s.get_dimensions(g) != 1
            else g.interpolate(0.5, normalized=True)
        )
        assembly = []
        names, name_keys = chart_names(t)
        for kind, attrs, part in components(t, kinds):
            ident = key + "/" + kind + ("/" + part if part else "")
            if kind == "RestrictedArea" and "restriction" not in attrs:
                attrs["restriction"] = [None]
            if kind == "HarbourFacility" and "categoryOfHarbourFacility" not in attrs:
                attrs["categoryOfHarbourFacility"] = [None]
            if (
                kind == "SmallCraftFacility"
                and "categoryOfSmallCraftFacility" not in attrs
            ):
                attrs["categoryOfSmallCraftFacility"] = [None]
            if (
                names
                and kind
                not in ("Building", "SpanFixed", "SpanOpening", "RadarReflector")
                and (kind.startswith("osea:") or "featureName" in BINDINGS[kind])
            ):
                attrs["featureName"] = [dict(entry) for entry in names]
            validate(kind, attrs, report)
            report["families"][kind] += 1
            report["mapped"].update(attrs.keys())
            reach = max(
                [
                    number(v) or 0
                    for k, v in t.items()
                    if k.startswith("seamark:light:") and k.endswith(":range")
                ]
                + [0]
            )
            extra = (max(1, reach) if kind.startswith("Light") else 0.12) / 60
            dx = extra / max(0.1, math.cos(math.radians(anchor.y)))
            x, y, u, v = g.bounds
            record = dict(
                osm=key,
                id=ident,
                g=g,
                anchor=anchor,
                symbol=not assembly,
                display=(
                    max(-180, x - dx),
                    max(-90, y - extra),
                    min(180, u + dx),
                    min(90, v + extra),
                ),
                origin=origin,
                tags=t,
                attrs=attrs,
                links=[],
            )
            record["class"] = kind
            if assembly:
                parent = assembly[0]
                relation = "osea:coLocated"
                if kind.startswith("Light") or kind in (
                    "RadarReflector",
                    "RadarTransponderBeacon",
                    "Daymark",
                    "FogSignal",
                    "PhysicalAISAidToNavigation",
                ):
                    if parent["class"].endswith(("Buoy", "Beacon")) or parent[
                        "class"
                    ] in ("Landmark", "LightVessel", "LightFloat"):
                        relation = "StructureEquipment"
                if kind.startswith("Span"):
                    relation = "BridgeAggregation"
                parent["links"].append([relation, ident])
                record["links"].append([relation, parent["id"]])
            if kind in ("SmallCraftFacility", "HarbourFacility"):
                contact = {}
                if "vhf" in t:
                    contact["communicationChannel"] = [t["vhf"]]
                for k in ("phone", "contact:phone", "email", "contact:email"):
                    if k in t:
                        contact.setdefault("telecommunications", []).append(
                            {"telecommunicationIdentifier": t[k]}
                        )
                for k in ("website", "contact:website"):
                    if k in t:
                        contact.setdefault("onlineResource", []).append(
                            {"linkage": t[k]}
                        )
                if contact:
                    cid = key + "/ContactDetails"
                    attrs["osea:information"] = {
                        cid: {"type": "ContactDetails", "attributes": contact}
                    }
                    record["links"].append(["AdditionalInformation", cid])
                    report["mapped"]["ContactDetails"] += 1
            assembly.append(record)
        # Attribute-level coverage uses a conservative leave-one-out comparison.
        # Redundant evidence stays in the preserved-only bucket.
        primary = list(components(t, kinds))
        for k in t:
            without = dict(t)
            del without[k]
            translated = list(components(without, classify(without))) != primary
            if k in name_keys and any("featureName" in r["attrs"] for r in assembly):
                translated = True
            if k in (
                "phone",
                "contact:phone",
                "email",
                "contact:email",
                "website",
                "contact:website",
                "vhf",
            ) and any("osea:information" in r["attrs"] for r in assembly):
                translated = True
            report["mappedSource" if translated else "unmappedPreserved"][k] += 1
        records.extend(assembly)
    scales(records, metric, view if context else None)
    records = [r for r in records if r["g"].intersects(rect)]
    report["mapped"]["scaleMinimum"] = len(records)
    return grid, levels, records, report


def build(cache, output, region, geo, model, step, level):
    start = time.monotonic()
    plan = config("europe-v1")
    spec = json.loads((cache / "lock.json").read_text())[region]
    if spec["view"] != plan["regions"][region]["view"]:
        raise ValueError("stale coverage lock")
    context = hazard_coverage(spec)
    hazards = []
    files = [cache / i["file"] for i in spec["inputs"]]
    for f, item in zip(files, spec["inputs"]):
        if digest(f) != item["sha256"]:
            raise ValueError("OSM checksum mismatch")
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        db = Store(Path(tmp) / "objects.sqlite")
        supplements = [i.get("referencesOnly", False) for i in spec["inputs"]]
        if supplements != sorted(supplements) or supplements[0]:
            raise ValueError("reference sources must follow primary inputs")
        if any("filter" in a and "sourceSha256" not in a for a in spec["inputs"]):
            raise ValueError("freeze reference inputs before generation")
        db.load(files, supplements.index(True) if any(supplements) else None)
        grid, levels, records, report = prepare(
            db, geo, spec["view"], plan["shoreMetres"], step, hazards
        )
        db.db.close()
    if region == "venice":
        if not any(r[0] == "r3049430" for r in report["waterCorrections"]):
            raise ValueError("lagoon relation lost")
        for dry, wet in levels:
            if not wet.covers(Point(12.35, 45.41)) or not dry.covers(
                Point(12.34, 45.435)
            ):
                raise ValueError("lagoon regression")
    if len(grid) > 128:
        raise ValueError("region requires subdivision")
    tiles_out, uncompressed = emit(
        output, region, grid, levels, records, level, report, context, hazards, model
    )
    report.update(
        inputBytes=sum(f.stat().st_size for f in files),
        rawBytes=uncompressed,
        outputBytes=sum(t["length"] for t in tiles_out),
        seconds=time.monotonic() - start,
        peakKiB=resource.getrusage(resource.RUSAGE_SELF).ru_maxrss,
    )
    product = dict(
        region=region,
        sources=spec,
        tiles=tiles_out,
        level=level,
        bathymetry=bool(model),
        step=step,
    )
    (output / f"{region}.report.json").write_text(
        json.dumps(report, sort_keys=True, indent=2)
    )
    (output / f"{region}.region.json").write_text(
        json.dumps(product, sort_keys=True, indent=2)
    )
    print(
        region,
        len(grid),
        report["retained"],
        report["outputBytes"],
        round(report["seconds"], 2),
        flush=True,
    )


def emit(
    output,
    region,
    grid,
    levels,
    records,
    level,
    report,
    context=None,
    hazards=None,
    model=None,
):
    tiles_out = []
    uncompressed = 0
    for b in grid:
        name = tile_id(b) + ".osea"
        cell = box(*b)
        deep = bool(
            context is not None
            and context.covers(cell.buffer(0.25).envelope)
            and not report["rejections"].get("missing-reference", 0)
            and offshore(cell, levels[-1][0], hazards, model)
        )
        sections = list(blocks(b, levels, records, deep))
        data = pack_tile(b, sections, level)
        tmp = output / (name + ".tmp")
        tmp.write_bytes(data)
        tmp.replace(output / name)
        uncompressed += sum(len(sec[-1]) for sec in sections)
        tiles_out.append(
            dict(
                id=name,
                bounds=b,
                display=s.total_bounds([box(*sec[4]) for sec in sections]).tolist(),
                sha256=hashlib.sha256(data).hexdigest(),
                length=len(data),
                features=sum(sec[2] for sec in sections if sec[0]),
                region=region,
                state="available",
                reducePattern=deep,
            )
        )
    return tiles_out, uncompressed


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("cache", type=Path)
    p.add_argument("output", type=Path)
    p.add_argument("regions", nargs="*")
    p.add_argument("--level", type=int, choices=[15, 19, 22], default=19)
    p.add_argument("--step", type=float, choices=[0.125, 0.25, 0.5], default=0.25)
    p.add_argument("--bathymetry", action="store_true")
    a = p.parse_args()
    geo = Geography(a.cache)
    model = None
    if a.bathymetry:
        import rasterio

        path = a.cache / "etopo.tif"
        if digest(path) != config("etopo")["sha256"]:
            raise ValueError("ETOPO checksum mismatch")
        model = rasterio.open(path)
    failures = {}
    for name in a.regions or config("europe-v1")["regions"]:
        try:
            build(a.cache, a.output, name, geo, model, a.step, a.level)
        except Exception:
            failures[name] = traceback.format_exc()
            print(failures[name], flush=True)
    if failures:
        (a.output / "failures.json").write_text(json.dumps(failures))
        raise SystemExit(1)
