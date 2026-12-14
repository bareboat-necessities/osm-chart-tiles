"""Compare tile steps under identical geography, features and visibility thresholds."""

import argparse
import json
import subprocess
import tempfile
import time
from pathlib import Path

from codec import blocks, pack_tile
from generate import prepare
from objects import Store
from sources import config, digest
from spatial import Geography, box, tiles, union, Point


def benchmark(cache, name, geo, reader):
    plan = config("europe-v1")
    region = json.loads((cache / "lock.json").read_bytes())[name]
    inputs = region["inputs"]
    paths = [cache / a["file"] for a in inputs]
    if any(digest(path) != a["sha256"] for path, a in zip(paths, inputs)):
        raise ValueError("source checksum")
    stop = next((i for i, a in enumerate(inputs) if a.get("referencesOnly")), None)
    view = box(*region["view"])
    # Compose exactly once on the largest grid. Each trial then tiles the same area.
    footprint = union(box(*b) for b in tiles(view.bounds, 0.5)).envelope
    result = {"region": name, "bounds": footprint.bounds, "steps": {}}
    with tempfile.TemporaryDirectory() as d:
        db = Store(Path(d) / "objects.sqlite")
        db.load(paths, stop)
        _, surfaces, records, report = prepare(
            db, geo, footprint.bounds, plan["shoreMetres"], 0.5
        )
        db.db.close()
        result["records"] = len(records)
        for step in (0.125, 0.25, 0.5):
            cells = list(tiles(footprint.bounds, step))
            values = dict(
                tiles=len(cells),
                bytes=0,
                viewBytes=0,
                viewTiles=0,
                viewDecoded=0,
                encodeSeconds=0,
            )
            owners = set()
            for b in cells:
                before = time.perf_counter()
                data = pack_tile(b, blocks(b, surfaces, records, False), 19)
                values["encodeSeconds"] += time.perf_counter() - before
                values["bytes"] += len(data)
                if not box(*b).intersects(view):
                    continue
                values["viewBytes"] += len(data)
                values["viewTiles"] += 1
                f = Path(d) / "cell.osea"
                f.write_bytes(data)
                run = subprocess.run(
                    [
                        reader,
                        f,
                        "--bounds",
                        *map(str, view.bounds),
                        "--scale",
                        "25000",
                        "--dump",
                    ],
                    capture_output=True,
                    check=True,
                )
                values["viewDecoded"] += json.loads(run.stderr)["decoded"]
                for line in run.stdout.splitlines():
                    row = json.loads(line)
                    if row["owner"] and view.covers(
                        Point(*(v / 1e7 for v in row["anchor"]))
                    ):
                        if row["id"] in owners:
                            raise ValueError("duplicate owner")
                        owners.add(row["id"])
            values["owners"] = len(owners)
            if step == 0.125:
                reference = owners
            elif owners != reference:
                raise ValueError("scale-filtered owners changed across grid steps")
            result["steps"][step] = values
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("cache", type=Path)
    parser.add_argument("regions", nargs="+")
    parser.add_argument("--reader", type=Path, default=Path("build/osea-inspect"))
    args = parser.parse_args()
    geo = Geography(args.cache)
    for name in args.regions:
        print(json.dumps(benchmark(args.cache, name, geo, args.reader)), flush=True)
