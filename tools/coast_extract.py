"""Stream one Geofabrik PBF once for membership and once for located objects."""

import argparse
from collections import Counter, OrderedDict
from contextlib import ExitStack
import json
from pathlib import Path
import tempfile
import struct

import cbor2
import osmium
import shapely as s
import zstandard as zstd

from coast_plan import bounds
from model import classify
from objects import Store
from sources import digest, fetch


class Relations(Store):
    """Use the same relation assembler with already located complete ways."""

    def __init__(self, path):
        super().__init__(path)
        self.db.execute("CREATE TABLE way(id INTEGER PRIMARY KEY,line BLOB)")
        self.restricted = False
        self.admitted = set()

    def geometry(self, k, stack=(), linear=False):
        if k[0] == "w":
            row = self.db.execute(
                "SELECT line FROM way WHERE id=?", (int(k[1:]),)
            ).fetchone()
            if row is None:
                raise ValueError("missing-reference")
            return s.from_wkb(row[0])
        return super().geometry(k, stack, linear)

    def scan(self, path):
        roots = []
        with self.db:
            for o in osmium.FileProcessor(str(path), osmium.osm.RELATION):
                tags = dict(o.tags)
                key = "r" + str(o.id)
                keep = bool(classify(tags))
                refs = [(m.type + str(m.ref), m.role) for m in o.members]
                if keep:
                    roots.append(key)
                    self.admitted.add(key)
                self.db.execute(
                    "INSERT INTO obj VALUES(?,?,?,?,?,?)",
                    (
                        key,
                        o.version,
                        json.dumps(tags),
                        json.dumps(refs),
                        0,
                        o.timestamp.isoformat(),
                    ),
                )
        wanted = set()
        visited = set()
        while roots:
            k = roots.pop()
            if k in visited:
                continue
            visited.add(k)
            try:
                refs = self.find(k)[1]
            except ValueError:
                continue
            for key, role in refs:
                if key[0] == "w":
                    wanted.add(int(key[1:]))
                if key[0] == "r":
                    roots.append(key)
        return wanted


# Sorted 64-bit key, 2 bits for type, 40 for ID and 22 for revision.
# Only revisions newer than one can supersede an existing object.
def revision(kind, ident, version):
    if not 0 < ident < 1 << 40 or not 0 < version < 1 << 22:
        raise ValueError("OSM id or revision outside routing index")
    return ("nwr".index(kind) << 62) | (ident << 22) | version


def filename(cell, source):
    return f"{source}.{cell[0]}.{cell[1]}.cbor.zst"


class Streams:
    """Bound file descriptors and codec memory even for Arctic-sized extracts."""

    def __init__(self, limit=192):
        self.limit = limit
        self.opened = OrderedDict()
        self.written = set()

    def write(self, path, data):
        if path not in self.opened:
            if len(self.opened) >= self.limit:
                self.opened.popitem(last=False)[1].close()
            mode = "ab" if path in self.written else "wb"
            self.opened[path] = zstd.ZstdCompressor(level=2).stream_writer(
                path.open(mode)
            )
            self.written.add(path)
        self.opened.move_to_end(path)
        self.opened[path].write(data)

    def close(self):
        while self.opened:
            self.opened.popitem()[1].close()


def extract(plan, source, path, out):
    out.mkdir(parents=True, exist_ok=True)
    who = sorted(plan["sources"]).index(source)
    ctx = plan["policy"]["contextDegrees"]
    cells = [
        cell
        for job in plan["jobs"].values()
        for cell, names in job["cells"]
        if source in names
    ]
    if not cells:
        raise ValueError("source has no planned coverage")
    windows = [s.box(*bounds(cell)).buffer(ctx).envelope for cell in cells]
    tree = s.STRtree(windows)
    outputs = Streams()
    rejected = Counter()
    counts = Counter()
    with tempfile.TemporaryDirectory() as tmp, ExitStack() as stack:
        stack.callback(outputs.close)
        rel = Relations(Path(tmp) / "members.sqlite")
        stack.callback(rel.db.close)
        wanted = rel.scan(path)
        journal = out / (source + ".versions")
        versions = stack.enter_context(journal.open("wb", buffering=1 << 20))
        last = 0

        def remember(kind, ident, version):
            nonlocal last
            if version <= 1:
                return
            value = revision(kind, ident, version)
            if value <= last:
                raise ValueError("expected sorted Geofabrik PBF")
            versions.write(struct.pack("<Q", value))
            last = value

        factory = osmium.geom.WKBFactory()
        processor = osmium.FileProcessor(
            str(path), osmium.osm.NODE | osmium.osm.WAY
        ).with_locations("sparse_mem_array")
        date = processor.header.get("osmosis_replication_timestamp")
        if not date:
            raise ValueError("missing PBF replication timestamp")
        queue = []

        def flush():
            if not queue:
                return
            geoms = s.from_wkb([q[-1] for q in queue])
            for i, j in tree.query(geoms, predicate="intersects").T:
                j = int(j)
                outputs.write(out / filename(cells[j], source), cbor2.dumps(queue[i]))
                counts["routed"] += 1
            queue.clear()

        def route(key, t, origin, data):
            queue.append((key, t, origin, data))
            if len(queue) >= 4096:
                flush()

        for count, o in enumerate(processor, 1):
            if count % 10000000 == 0:
                print(
                    source,
                    count,
                    "objects examined",
                    counts["routed"],
                    "routed",
                    flush=True,
                )
            # Before filtering or routing, record even tag removals and moves.
            if o.is_node():
                remember("n", o.id, o.version)
            way = o.is_way()
            needed = way and o.id in wanted
            if not o.tags and not needed and (not way or o.version <= 1):
                continue
            t = dict(o.tags)
            building = "building" in t
            candidate = building or bool(classify(t))
            if not candidate and not needed and (not way or o.version <= 1):
                continue
            try:
                encoded = bytes.fromhex(
                    factory.create_linestring(o.nodes)
                    if way
                    else factory.create_point(o.location)
                )
            except (osmium.InvalidLocationError, RuntimeError):
                rejected["invalid-or-incomplete-geometry"] += 1
                continue
            if way:
                remember("w", o.id, o.version)
            if needed:
                rel.db.execute("INSERT INTO way VALUES(?,?)", (o.id, encoded))
            if not candidate:
                continue
            area = (
                way
                and len(o.nodes) > 3
                and o.nodes.is_closed()
                and t.get("area") != "no"
                and not (
                    t.get("highway")
                    or t.get("natural") == "coastline"
                    or t.get("route")
                )
            )
            # A closed way can enclose a complete cell. Route by its filled area.
            if area:
                try:
                    polygon = s.Polygon(s.from_wkb(encoded))
                    if not polygon.is_valid:
                        raise ValueError("invalid-area")
                    encoded = polygon.wkb
                except ValueError:
                    rejected["invalid-area"] += 1
                    continue
            route(
                o.type_str() + str(o.id),
                t,
                [o.version, who, o.timestamp.isoformat(), []],
                encoded,
            )
        for key, version in rel.db.execute(
            "SELECT id,rev FROM obj WHERE rev>1 ORDER BY CAST(substr(id,2) AS INTEGER)"
        ):
            remember("r", int(key[1:]), version)
        for key, t, origin in rel.candidates():
            if key not in rel.admitted:
                continue
            try:
                g = rel.geometry(key)
            except ValueError as exc:
                rejected[str(exc)] += 1
                continue
            origin[1] = who
            route(key, t, origin, g.wkb)
        flush()
    files = {}
    for cell in cells:
        target = out / filename(cell, source)
        files[target.name] = digest(target) if target in outputs.written else None
    meta = dict(
        url=plan["sources"][source],
        sha256=digest(path),
        date=date,
        bytes=path.stat().st_size,
        files=files,
        revisionSha256=digest(journal),
        rejected=rejected,
        counts=counts,
    )
    (out / (source + ".json")).write_text(json.dumps(meta, sort_keys=True))
    print(source, date, len(cells), len(files), counts, rejected, flush=True)


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("plan", type=Path)
    p.add_argument("source")
    p.add_argument("output", type=Path)
    p.add_argument("--pbf", type=Path)
    a = p.parse_args()
    plan = json.loads(a.plan.read_bytes())
    path = a.pbf or Path(a.source + ".osm.pbf")
    if not a.pbf:
        fetch(dict(url=plan["sources"][a.source], bytes=5 << 30), path, True)
    extract(plan, a.source, path, a.output)
