"""OSEA 1 block writer. Geometry is stored as delta E7 paths, never native structs."""

from spatial import *
import cbor2, struct, zstandard as zstd, hashlib
from itertools import groupby

HEAD = struct.Struct("<4sHH4iI")
ENTRY = struct.Struct("<BBHI4iIII")


def e7(p):
    return [round(x * 10000000) for x in p]


def paths(g, dim):
    # Path tags 0 point, 1 line, 2 new polygon, 3 hole.
    def path(coords, tag):
        x = y = 0
        v = [tag]
        for p in coords:
            u, w = e7(p)
            v.extend([u - x, w - y])
            x, y = u, w
        return v

    for h in parts(g, dim):
        if dim == 2:
            yield path(h.exterior.coords, 2)
            for ring in h.interiors:
                yield path(ring.coords, 3)
        else:
            yield path(h.coords, dim)


def encode(rows):
    pool = {}

    def intern(v):
        return pool.setdefault(v, len(pool))

    values = []
    for r in rows:
        src = [[intern(k), intern(v)] for k, v in sorted(r.get("tags", {}).items())]
        values.append(
            [
                r["id"],
                intern(r["class"]),
                r.get("attrs", {}),
                src,
                r.get("links", []),
                r.get("origin", []),
                r.get("anchorE7"),
                r.get("owner", False),
                r["paths"],
                r.get("edges", []),
                r.get("reason", ""),
            ]
        )
    return cbor2.dumps([list(pool), values], canonical=True)


def quantized_anchor(point, bounds):
    # Clamp rounded E7 coordinates to the anchor's half-open grid cell.
    # The same grid width applies to every fragment, including non-owners.
    xy = point.coords[0]
    cell = e7([bounds[2] - bounds[0], bounds[3] - bounds[1]])
    result = []
    for x, rounded, step in zip(xy, e7(xy), cell):
        low = math.floor(x / (step / 1e7)) * step
        result.append(max(low, min(low + step - 1, rounded)))
    return result


def clipped_parts(g, rect, b):
    # A harbour site may combine pier lines with terminal polygons. GEOS
    # precision overlays require homogeneous input. Clip each member at its
    # own dimension, keeping one relation identity and one symbol anchor.
    if g.geom_type in ("GeometryCollection", "MultiPoint"):
        for member in g.geoms:
            yield from clipped_parts(member, rect, b)
        return
    d = int(s.get_dimensions(g))
    if d == 0 and not owns(b, g):
        return
    if not g.intersects(rect):
        return
    clipped = cut(g, rect)
    if d == 1:
        clipped = union(
            line
            for line in parts(clipped, 1)
            if line.bounds[0] != b[2] and line.bounds[1] != b[3]
        )
    coords = list(paths(clipped, d))
    if not coords:
        return
    edges = list(paths(cut(g.boundary, rect), 1)) if d == 2 else []
    yield coords, edges, clipped.bounds


def fragment(r, b):
    g = r["g"]
    pieces = list(clipped_parts(g, box(*b), b))
    if not pieces:
        return
    if len(pieces) == 1:
        coords, edges, bounds = pieces[0]
    else:
        coords = [path for paths_, _, _ in pieces for path in paths_]
        edges = [path for _, lines, _ in pieces for path in lines]
        bounds = s.total_bounds([box(*extent) for _, _, extent in pieces])
    x, y, u, v = g.bounds
    w, south, e, n = r["display"]
    x0, y0, x1, y1 = bounds
    display = (x0 + w - x, y0 + south - y, x1 + e - u, y1 + n - v)
    return {
        **r,
        "paths": coords,
        "edges": edges,
        "anchorE7": quantized_anchor(r["anchor"], b),
        "owner": owns(b, r["anchor"]) and r["symbol"],
        "bbox": display,
    }


def blocks(b, levels, records, deep):
    rect = box(*b)
    for i, (land, sea) in enumerate(levels):
        rows = []
        for k, g in zip(["LandArea", "UnsurveyedArea"], partition(land, rect)):
            if g.is_empty:
                continue
            row = {"id": tile_id(b) + "/" + k, "class": k, "paths": list(paths(g, 2))}
            # If a real shoreline follows the frame of an otherwise water-only
            # cell, preserve its evidence on the sole surface row.
            if not rows:
                row["edges"] = list(paths(cut(land.boundary, rect), 1))
            if k == "UnsurveyedArea":
                row["attrs"] = {"osea:reducePattern": deep}
            rows.append(row)
        yield 0, i, len(rows), 0, b, encode(rows)
    rows = [f for r in records if (f := fragment(r, b))]
    rows.sort(key=lambda r: (-r["scale"], *r["anchorE7"], r["id"]))
    for scale, items in groupby(rows, key=lambda r: r["scale"]):
        group = list(items)
        for j in range(0, len(group), 64):
            block = group[j : j + 64]
            bounds = s.total_bounds([box(*r["bbox"]) for r in block])
            yield 1, 0, len(block), scale, bounds, encode(block)


def pack_tile(b, sections, level):
    sections = list(sections)
    header = HEAD.pack(b"OSEA", 1, 1, *e7(b), len(sections))
    index = bytearray()
    data = bytearray()
    z = zstd.ZstdCompressor(level=level, write_checksum=True)
    for kind, lod, count, scale, bounds, raw in sections:
        enc = z.compress(raw)
        if max(len(raw), len(enc)) > 8 << 20:
            raise ValueError("oversize section")
        offset = len(header) + ENTRY.size * len(sections) + len(data)
        index.extend(
            ENTRY.pack(kind, lod, count, scale, *e7(bounds), offset, len(enc), len(raw))
        )
        data.extend(enc)
    return header + index + data
