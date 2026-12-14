"""Generate assigned cells with complete neighbours. Never promote a partial shard."""

import argparse
from concurrent.futures import ProcessPoolExecutor
from contextlib import ExitStack
from collections import Counter
import json
from pathlib import Path
import resource
import subprocess
import time
import traceback

import cbor2
import numpy as np
import shapely as s
import zstandard as zstd

from audit import preservation, audit_tiles
from coast_extract import filename, revision
from coast_plan import bounds
from distribution import put, serial, sha
from generate import prepare, emit
from sources import config, digest
from spatial import Geography, tile_id


class Located:
    def __init__(self, paths, journals=()):
        self.items = {}
        for path in paths:
            with zstd.ZstdDecompressor().stream_reader(
                path.open("rb"), read_across_frames=True
            ) as reader:
                decoder = cbor2.CBORDecoder(reader)
                while True:
                    try:
                        key, t, origin, data = decoder.decode()
                    except cbor2.CBORDecodeEOF:
                        break
                    prior = self.items.get(key)
                    if prior is None or origin[0] > prior[1][0]:
                        self.items[key] = (t, origin, data)

        if journals and self.items:
            # A higher revision may have lost its nautical purpose or moved
            # entirely out of this tile. It will be absent from the spatial bin.
            keys = list(self.items)
            wanted = np.array(
                [revision(k[0], int(k[1:]), self.items[k][1][0]) for k in keys],
                dtype="<u8",
            )
            for path in journals:
                if not path.stat().st_size:
                    continue
                versions = np.memmap(path, mode="r", dtype="<u8")
                positions = np.searchsorted(versions, wanted, side="right")
                newer = versions[np.minimum(positions, len(versions) - 1)]
                for i in np.flatnonzero(
                    (newer > wanted) & ((newer >> 22) == (wanted >> 22))
                ):
                    self.items.pop(keys[i], None)
                del versions

    def candidates(self):
        for k in sorted(self.items):
            t, origin, _ = self.items[k]
            yield k, t, origin

    def geometry(self, key):
        return s.from_wkb(self.items[key][2])


def setup(cache):
    global geo
    geo = Geography(cache)


def build_one(args):
    cell, names, meta, src, out, reader, context = args
    edges = []
    start = time.monotonic()
    b = bounds(cell)
    files = []
    for k in names:
        name = filename(cell, k)
        if name not in meta[k]["files"]:
            raise ValueError("missing cell inventory " + name)
        if meta[k]["files"][name] is not None:
            if digest(src / name) != meta[k]["files"][name]:
                raise ValueError("changed routed objects")
            files.append(src / name)
    ident = tile_id(b)
    db = Located(
        files, [src / (k + ".versions") for k in names] if len(names) > 1 else []
    )
    grid, levels, records, report = prepare(
        db, geo, b, config("europe-v1")["shoreMetres"], 0.25, context=context
    )
    del db
    result, raw = emit(out, ident, grid, levels, records, 19, report)
    del levels, records
    tile = result[0]
    tile["inputs"] = names
    run = subprocess.run(
        [str(reader), str(out / tile["id"]), "--verify"], stderr=subprocess.PIPE
    )
    if run.returncode:
        raise ValueError(tile["id"] + " " + run.stderr.decode())
    audit_tiles(
        out,
        dict(tiles=[dict(tile, pack=tile["id"], offset=0)], generation="local"),
        {},
        edges,
    )

    put(out, ident + ".evidence.zst", zstd.ZstdCompressor().compress(serial(report)))
    print(
        tile["id"],
        tile["features"],
        "features",
        tile["length"],
        "bytes",
        round(time.monotonic() - start, 2),
        "s",
        flush=True,
    )
    return tile, report, raw, edges, resource.getrusage(resource.RUSAGE_SELF).ru_maxrss


def build(plan, job, cache, src, out, reader, workers=1):
    out.mkdir(parents=True, exist_ok=True)
    assignment = plan["jobs"][job]
    meta = {
        k: json.loads((src / (k + ".json")).read_bytes()) for k in assignment["inputs"]
    }
    for k in meta:
        if digest(src / (k + ".versions")) != meta[k]["revisionSha256"]:
            raise ValueError("changed revision index")
        if meta[k]["url"] != plan["sources"][k]:
            raise ValueError("wrong extract")
    summary = Counter()
    details = {}
    results = []
    edges = []
    args = [
        (cell, names, meta, src, out, reader, plan["policy"]["contextDegrees"])
        for cell, names in assignment["cells"]
    ]
    peak = 0
    with ExitStack() as stack:
        if workers > 1:
            pool = stack.enter_context(
                ProcessPoolExecutor(
                    max_workers=workers, initializer=setup, initargs=(cache,)
                )
            )
            jobs = pool.map(build_one, args, chunksize=1)
        else:
            setup(cache)
            jobs = map(build_one, args)
        for tile, report, raw, checked, memory in jobs:
            edges.extend(checked)
            peak = max(peak, memory)
            # Aggregate counters for the catalog. Leave full object-level evidence
            # in the worker artifact to keep the published report bounded.
            preservation({tile["id"]: report})
            for field, value in report.items():
                if isinstance(value, dict):
                    details.setdefault(field, Counter()).update(value)
                elif isinstance(value, int):
                    summary[field] += value
            results.append(tile)
            summary.update(rawBytes=raw, outputBytes=tile["length"])
    for value in meta.values():
        value.pop("files")
    manifest = dict(
        plan=sha(serial(plan)),
        job=job,
        edges=edges,
        tiles=results,
        sources=meta,
        report=dict(**details, **summary),
        peakKiB=peak,
    )
    put(out, "worker-" + job + ".json", serial(manifest))


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("plan", type=Path)
    p.add_argument("job")
    p.add_argument("cache", type=Path)
    p.add_argument("source", type=Path)
    p.add_argument("output", type=Path)
    p.add_argument("--reader", type=Path, default=Path("build/osea-inspect"))
    p.add_argument("--workers", type=int, choices=range(1, 5), default=1)
    a = p.parse_args()
    try:
        build(
            json.loads(a.plan.read_bytes()),
            a.job,
            a.cache,
            a.source,
            a.output,
            a.reader,
            a.workers,
        )
    except Exception:
        a.output.mkdir(parents=True, exist_ok=True)
        (a.output / ("worker-" + a.job + ".failure.txt")).write_text(
            traceback.format_exc()
        )
        raise
