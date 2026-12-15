"""Compose complete, independently verified regional batches with the live chart."""

from copy import deepcopy
import json
from pathlib import Path

from audit import audit_tiles, preservation
from coast_assemble import signatures
from coast_plan import bounds
from distribution import finish, put, serial, sha, validate
from incremental import repack
from spatial import tile_id


class SeamConflict(ValueError):
    def __init__(self, first, second, edge):
        super().__init__(f"surface seam {first} {second} at {edge}")
        self.regions = {k.removeprefix("coast-") for k in (first, second)}


def check_seams(tiles):
    grid = {tuple(t["bounds"][:2]): t for t in tiles}
    if len(grid) != len(tiles):
        raise ValueError("duplicate cell")
    for (x, y), t in grid.items():
        for near, a, b in [((x + 0.25, y), "E", "W"), ((x, y + 0.25), "N", "S")]:
            other = grid.get(near)
            if other and t["seams"][a] != other["seams"][b]:
                raise SeamConflict(t["region"], other["region"], near)


def evidence(c, root, fetch):
    def read(key):
        path = root / key
        if Path(key).name != key:
            raise ValueError("bad evidence name")
        if not path.exists():
            put(root, key, fetch(key))
        data = path.read_bytes()
        if sha(data) != c["assets"][key]["sha256"]:
            raise ValueError("bad retained evidence")
        return data

    # Bootstrap the twelve original windows, whose catalogs predate edge hashes.
    for t in c["tiles"]:
        if "seams" not in t:
            read(t["pack"])
            edges = []
            audit_tiles(root, dict(tiles=[t], generation="bootstrap"), {}, edges)
            t["seams"] = signatures(t["bounds"], edges)
    (name,) = [n for n in c["assets"] if n.endswith(".preservation.json")]
    reports = json.loads(read(name))
    if set(reports) != set(c["sources"]):
        raise ValueError("preservation coverage mismatch")
    return reports


def reconcile(plan, prior, batch, root, reader, fetch, *, completed=()):
    """Never expose a raw subset. Preserve old cells until their replacement passes."""
    identity = sha(serial(plan))
    if plan["pilot"] or batch.get("regionalBatch") != identity:
        raise ValueError("wrong regional plan")
    validate(root, batch, reader)
    fresh = deepcopy(batch)
    reports = evidence(fresh, root, fetch)
    del fresh["regionalBatch"], fresh["generation"]
    jobs = {"coast-" + j: v for j, v in plan["jobs"].items()}
    allowed = set(jobs) | {"offshore"}
    incoming = set(fresh["sources"])
    if not incoming or incoming - allowed:
        raise ValueError("unplanned region")
    updated = {t["id"] for t in fresh["tiles"]}
    for key in incoming:
        if key != "offshore":
            expected = {
                tile_id(bounds(cell)) + ".osea" for cell, _ in jobs[key]["cells"]
            }
            if {t["id"] for t in fresh["tiles"] if t["region"] == key} != expected:
                raise ValueError("incomplete regional batch")
        fresh["sources"][key]["planSha256"] = identity
    done = set(completed) | incoming
    old = deepcopy(prior)
    if old:
        previous_order = old.get("sourceOrder", [])
        if (
            fresh["sourceOrder"][: len(previous_order)] != previous_order
            or (
                old["mapping"] != fresh["mapping"]
                and (old["mapping"], fresh["mapping"]) != (2, 3)
            )
            or any(
                old[k] != fresh[k]
                for k in ("format", "schema", "extensions", "grid", "basemap")
            )
        ):
            raise ValueError("incompatible baseline")
        previous_reports = evidence(old, root, fetch)
        retained = [t for t in old["tiles"] if t["id"] not in updated]
        fresh["tiles"].extend(retained)
        kept = {t["region"] for t in retained}
        if kept & incoming:
            raise ValueError("partial replacement of a region")
        for key in sorted(kept):
            source = old["sources"][key]
            fresh["sources"][key] = source
            fresh["regions"][key] = old["regions"][key]
            fresh["availability"][key] = old["availability"][key]
            reports[key] = previous_reports[key]
            for field in ("scamin", "mapping", "bindingIndex"):
                if field in old and (old[field] != fresh[field] or key not in allowed):
                    source.setdefault(field, old[field])
            for item in source.get("inputs", []):
                name = item.get("snapshot")
                if name:
                    fresh["assets"][name] = old["assets"][name]
            if source.get("planSha256") == identity:
                done.add(key)
            for name in source.get("inputKeys", []):
                meta = source.get("revisions", {}).get(
                    name, old["sourceInventory"][name]
                )
                latest = fresh["sourceInventory"].setdefault(
                    name, old["sourceInventory"][name]
                )
                if meta != latest:
                    source.setdefault("revisions", {})[name] = meta
                elif "revisions" in source:
                    source["revisions"].pop(name, None)
        if "offshore" in kept:
            fresh["bathymetry"] = old["bathymetry"]
        for name, oldmeta in old.get("sourceInventory", {}).items():
            newmeta = fresh["sourceInventory"].get(name)
            if newmeta and (
                newmeta["date"] < oldmeta["date"]
                or (
                    newmeta["url"] == oldmeta["url"]
                    and any(
                        newmeta.get(k) != oldmeta.get(k)
                        for k in ("date", "sha256", "bytes")
                    )
                )
            ):
                raise ValueError("stale or inconsistent source revisions")
    dates = set()
    for region, source in fresh["sources"].items():
        if source.get("planSha256") == identity:
            for key in source.get("inputKeys", []):
                meta = fresh["sourceInventory"][key]
                if meta["url"] != plan["sources"][key] or source.get("revisions"):
                    raise ValueError("wrong source for this plan")
                dates.add(meta["date"])
    if len(dates) > 1:
        raise ValueError("mixed OSM replication timestamps")
    fresh["tiles"].sort(key=lambda t: (t["region"], t["id"]))
    check_seams(fresh["tiles"])
    preservation(reports)
    fresh["progress"] = dict(
        planSha256=identity,
        expected=len(allowed),
        pending=sorted(allowed - done),
        complete=allowed <= done,
    )
    fresh["assets"] = {
        n: a for n, a in fresh["assets"].items() if not n.endswith(".preservation.json")
    }
    c = finish(root, fresh, reports)
    c, changed = repack(root, c, prior or {"tiles": [], "assets": {}}, None)
    validate(root, c, reader, retained=prior)
    if len(serial(c)) > 32 << 20:
        raise ValueError("catalog exceeds reader limit")
    return c, changed


def trusted_plan(data):
    """Check the entire pinned grid before using the producer's dated source URLs."""
    import re
    from coast_plan import pinned, regional
    from sources import config

    plan = pinned(config("coast-v1"), None)
    (day,) = {
        re.search(r"-(\d{6})\.osm\.pbf$", url)[1] for url in data["sources"].values()
    }
    plan["sources"] = {
        k: v.replace("-latest.", "-" + day + ".") for k, v in plan["sources"].items()
    }
    if serial(plan) != serial(data):
        raise ValueError("not the pinned Europe plan")
    return regional(data)


def ready(plan, artifacts, scheduled, capacity):
    sources = {k.removeprefix("pbf-") for k in artifacts if k.startswith("pbf-")}
    # Replace narrow sample windows first, then fill the rest of the coast.
    from sources import config
    from spatial import tiles

    windows = {
        (round(w * 4), round(b * 4))
        for spec in config("europe-v1")["regions"].values()
        for w, b, _, _ in tiles(spec["view"])
    }
    candidates = [
        k
        for k, v in plan["jobs"].items()
        if k not in scheduled and sources.issuperset(v["inputs"])
    ]
    return sorted(
        candidates,
        key=lambda k: (
            not k.startswith("inland-northwestern-fed-district"),
            not any(tuple(cell) in windows for cell, _ in plan["jobs"][k]["cells"]),
        ),
    )[:capacity]


if __name__ == "__main__":
    import sys

    put(
        Path("."),
        "regions.json",
        serial(trusted_plan(json.loads(Path(sys.argv[1]).read_bytes()))),
    )
