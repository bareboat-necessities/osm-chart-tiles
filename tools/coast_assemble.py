"""Reconcile the exact plan, input revisions and five levels of tile seams."""

import argparse
import json
from pathlib import Path
from audit import preservation
from coast_plan import bounds
from distribution import template, pack_files, finish, put, BASE, serial, sha, validate
from sources import config
from spatial import tile_id, tiles


def check_edges(edges, cell, rows):
    x, y, e, n = [round(x * 1e7) for x in cell]
    required = {
        (i, a, b)
        for i in range(5)
        for a, b in [
            ((x, y), (x, n)),
            ((e, y), (e, n)),
            ((x, y), (e, y)),
            ((x, n), (e, n)),
        ]
    }
    for lod, a, b, h in rows:
        k = lod, tuple(a), tuple(b)
        if k not in required:
            raise ValueError("unplanned edge")
        required.remove(k)
        if k in edges:
            if edges.pop(k) != h:
                raise ValueError("surface seam " + str(k))
        else:
            edges[k] = h
    if required:
        raise ValueError("missing surface validation")


def assemble(plan, src, out, consume=False):
    out.mkdir(parents=True, exist_ok=True)
    c = template()
    c.update(
        profile="Coastal Europe community preview. Not for navigation. Final S-101 FC verification pending.",
        thematicCoverage="Full cells with OSM input limited to listed Geofabrik extracts. Consult tile.inputs, sourceOrder and sourceInventory. Empty areas do not imply safe water.",
        coastalPolicy=plan["policy"],
        extractIndexSha256=plan["indexSha256"],
        pilot=plan["pilot"],
        sourceOrder=sorted(plan["sources"]),
        sourceInventory={},
        regions={},
        scamin=2,
    )
    reports = {}
    edges = {}
    expected = sha(serial(plan))
    seen = set()
    for job, work in sorted(plan["jobs"].items()):
        result = json.loads((src / ("worker-" + job + ".json")).read_bytes())
        if (
            result["plan"] != expected
            or result["job"] != job
            or sorted(result["sources"]) != work["inputs"]
        ):
            raise ValueError("wrong worker inputs")
        for name, meta in result["sources"].items():
            if (
                meta["url"] != plan["sources"][name]
                or not meta["date"]
                or len(meta["sha256"]) != 64
                or c["sourceInventory"].setdefault(name, meta) != meta
            ):
                raise ValueError("inconsistent source revisions")
        name = "coast-" + job
        c["sources"][name] = dict(inputKeys=work["inputs"])
        c["regions"][name] = dict(tiles=[t["id"] for t in result["tiles"]])
        reports[name] = result["report"]
        c["availability"][name] = (
            "available"
            if any(t["features"] for t in result["tiles"])
            else "empty-nautical"
        )
        if len(result["edges"]) != 20 * len(work["cells"]):
            raise ValueError("edge count")
        for i, ((cell, inputs), tile) in enumerate(
            zip(work["cells"], result["tiles"], strict=True)
        ):
            b = bounds(cell)
            if (
                tile["id"] in seen
                or tile["id"] != tile_id(b) + ".osea"
                or list(b) != tile["bounds"]
                or inputs != tile["inputs"]
                or tile["state"] != "available"
            ):
                raise ValueError("unplanned, overlapping or incomplete coverage")
            seen.add(tile["id"])
            check_edges(edges, b, result["edges"][i * 20 : (i + 1) * 20])
            tile["region"] = name
            c["tiles"].append(tile)
    if not seen or set(c["sourceOrder"]) != set(c["sourceInventory"]):
        raise ValueError("missing source inventory")
    if len({meta["date"] for meta in c["sourceInventory"].values()}) != 1:
        raise ValueError("mixed OSM replication timestamps")
    if not plan["pilot"]:
        # Preserve the remote control tile and its padded bathymetry inputs.
        region = json.loads((src / "offshore.region.json").read_bytes())
        spec = config("europe-v1")["regions"]["offshore"]
        if (
            region["region"] != "offshore"
            or region["sources"]["view"] != spec["view"]
            or [t["bounds"] for t in region["tiles"]]
            != [list(b) for b in tiles(spec["view"])]
        ):
            raise ValueError("offshore coverage")
        c["sources"]["offshore"] = region["sources"]
        c["regions"]["offshore"] = spec
        c["bathymetry"] = config("etopo")
        c["tiles"].extend(region["tiles"])
        c["availability"]["offshore"] = (
            "available"
            if any(t["features"] for t in region["tiles"])
            else "empty-nautical"
        )
        reports["offshore"] = json.loads((src / "offshore.report.json").read_bytes())
        for item in region["sources"]["inputs"]:
            key = item["snapshot"]
            if Path(key).name != key:
                raise ValueError("snapshot path")
            data = (src / key).read_bytes()
            if key != sha(data) + ".osm.pbf":
                raise ValueError("bad snapshot")
            c["assets"][key] = dict(url=BASE + key, bytes=len(data), sha256=sha(data))
            put(out, key, data)
    preservation(reports)
    c["tiles"].sort(key=lambda t: (t["bounds"][0] // 2, t["bounds"][1], t["bounds"][0]))
    pack_files(src, out, c, 96 << 20, consume)
    c = finish(out, c, reports)
    validate(out, c)
    print(
        len(c["tiles"]),
        "validated tiles",
        len(c["assets"]),
        "assets",
        sum(a["bytes"] for a in c["assets"].values()),
        "bytes",
    )
    return c


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("plan", type=Path)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--consume", action="store_true")
    args = parser.parse_args()
    assemble(json.loads(args.plan.read_bytes()), args.source, args.output, args.consume)
