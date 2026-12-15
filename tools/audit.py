"""Independent post-encoding topology and semantic validation for a local release."""

import json, sys, struct
from pathlib import Path
from collections import Counter
import numpy as np
import shapely as s
import zstandard as zstd
import cbor2

HEAD = struct.Struct("<4sHH4iI")
ENTRY = struct.Struct("<BBHI4iIII")
from distribution import validate
from sources import config

LADDER = config("translation")["ladder"]


def coords(path):
    return np.array(path[1:], dtype=np.int64).reshape(-1, 2).cumsum(axis=0)


def surface(paths):
    rings = []
    for p in paths:
        if p[0] == 2:
            rings.append([])
        if p[0] not in (2, 3):
            raise ValueError("invalid surface ring")
        rings[-1].append(coords(p))
    result = s.MultiPolygon([s.Polygon(r[0], r[1:]) for r in rings])
    if not result.is_valid:
        raise ValueError(s.is_valid_reason(result))
    return result


def require(value, error):
    if not value:
        raise ValueError(error)


def frame_shore(rows, rect):
    """Only original shoreline segments lying exactly on the tile frame."""
    lo, hi = np.array(rect.bounds).reshape(2, 2)
    segments = []
    for row in rows:
        for path in row[9]:
            p = coords(path)
            a, z = p[:-1], p[1:]
            on = ((a == z) & ((a == lo) | (a == hi))).any(axis=1)
            if on.any():
                segments.extend(zip(a[on], z[on]))
    return s.MultiLineString(segments)


def seam_signature(land, shore, a, z, far_side):
    # Compare the land intervals on the west/south side and the exact real
    # shoreline intervals. Where the shoreline follows the grid, the two
    # tiles must show opposite surfaces and independently attest the line.
    from distribution import sha

    def intervals(g):
        lines = [line for line in s.get_parts(g) if line.length]
        return s.normalize(s.line_merge(s.MultiLineString(lines)).simplify(0)).wkb

    frame = s.LineString([a, z])
    dry = land.intersection(frame)
    real = shore.intersection(frame)
    if far_side and real.length:
        dry = dry.symmetric_difference(real)
    return sha(intervals(dry) + intervals(real))


def preservation(regions):
    counts = Counter()
    for region, data in regions.items():
        rejected = sum(
            n for reason, n in data["rejections"].items() if reason != "unrelated"
        )
        require(
            data["candidates"] == data["retained"] + rejected,
            "unaccounted candidates in " + region,
        )
        if "mappedSource" in data:
            kept = Counter(data["mappedSource"]) + Counter(data["unmappedPreserved"])
            require(
                kept == Counter(data["preserved"]),
                "unaccounted source keys in " + region,
            )
        counts.update(
            candidates=data["candidates"],
            retained=data["retained"],
            missingReferences=data["rejections"].get("missing-reference", 0),
        )
    return dict(counts)


def audit(root):
    catalog = json.loads((root / "catalog.json").read_bytes())
    validate(root, catalog)
    reports = [
        name for name in catalog["assets"] if name.endswith(".preservation.json")
    ]
    if "sources" in catalog:
        require(len(reports) == 1, "expected one preservation report")
        data = json.loads((root / reports[0]).read_bytes())
        require(
            data.keys() == catalog["sources"].keys(), "preservation coverage mismatch"
        )
        summary = preservation(data)
    else:
        summary = {}
    return audit_tiles(root, catalog, summary)


def audit_tiles(root, catalog, summary, edges=None):
    seam = {}
    symbols = set()
    identities = {}
    links = set()
    information = set()
    counts = Counter()
    visible = Counter()
    for tile in catalog["tiles"]:
        with (root / tile["pack"]).open("rb") as stream:
            stream.seek(tile["offset"])
            buf = stream.read(tile["length"])
        _, _, _, w, b, e, t, n = HEAD.unpack_from(buf)
        rect = s.box(w, b, e, t)
        for i in range(n):
            kind, lod, count, scale, *rest = ENTRY.unpack_from(
                buf, HEAD.size + i * ENTRY.size
            )
            pos, length, size = rest[-3:]
            pool, rows = cbor2.loads(
                zstd.ZstdDecompressor(max_window_size=8192).decompress(
                    buf[pos : pos + length], max_output_size=8 << 20
                )
            )
            if kind == 0:
                shapes = {pool[r[1]]: surface(r[8]) for r in rows}
                land = shapes.get("LandArea", s.Polygon())
                water = shapes.get("UnsurveyedArea", s.Polygon())
                require(land.intersection(water).area == 0, "surface overlap")
                require(land.union(water).equals(rect), "surface gap")
                counts["partitions"] += 1
                shore = frame_shore(rows, rect)
                for a, z in [
                    ((w, b), (w, t)),
                    ((e, b), (e, t)),
                    ((w, b), (e, b)),
                    ((w, t), (e, t)),
                ]:
                    key = lod, a, z
                    signature = seam_signature(land, shore, a, z, a == (w, b))
                    if edges is not None:
                        edges.append([lod, a, z, signature])
                    if key in seam:
                        counts["sharedEdges"] += 1
                        require(seam.pop(key) == signature, "surface seam " + str(key))
                    else:
                        seam[key] = signature
                continue
            for (
                ident,
                k,
                attrs,
                tags,
                assoc,
                origin,
                anchor,
                owner,
                paths,
                strokes,
                reason,
            ) in rows:
                counts["fragments"] += 1
                data = scale, anchor, attrs
                require(
                    identities.setdefault(ident, data) == data,
                    "inconsistent fragments " + ident,
                )
                require(
                    scale in LADDER and attrs["scaleMinimum"] == scale,
                    "threshold outside ladder",
                )
                for p in paths + strokes:
                    xy = coords(p)
                    require(
                        ((xy >= [w, b]) & (xy <= [e, t])).all(),
                        "coordinate outside tile",
                    )
                if owner:
                    require(
                        w <= anchor[0] < e
                        and b <= anchor[1] < t
                        and ident not in symbols,
                        "duplicate or misplaced symbol",
                    )
                    symbols.add(ident)
                    for d in [6000, 25000, 50000, 150000, 500000]:
                        if scale >= d:
                            visible[d] += 1
                information.update(attrs.get("osea:information", {}))
                for rel, target in assoc:
                    links.add((ident, rel, target))
    for src, rel, dst in links:
        if rel == "AdditionalInformation":
            require(dst in information, "missing contact")
        else:
            require(dst in identities, "missing association")
            require(identities[src][0] == identities[dst][0], "uncoordinated scale")
            require((dst, rel, src) in links, "missing reverse association")
    counts.update(
        anchors=len(symbols),
        logicalFeatures=len(identities),
        directedLinks=len(links),
        informationRecords=len(information),
    )
    return {
        "counts": dict(counts),
        "preservation": summary,
        "anchorsByScale": dict(sorted(visible.items())),
        "generation": catalog["generation"],
    }


if __name__ == "__main__":
    print(json.dumps(audit(Path(sys.argv[1])), indent=2))
