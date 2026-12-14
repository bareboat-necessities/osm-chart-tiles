"""Independent post-encoding topology and semantic validation for a local release."""

import json, sys, struct
from pathlib import Path
from collections import Counter
import numpy as np
import shapely as s
import zstandard as zstd
import cbor2
from codec import HEAD, ENTRY
from distribution import validate
from model import LADDER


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
                for a, z in [
                    ((w, b), (w, t)),
                    ((e, b), (e, t)),
                    ((w, b), (e, b)),
                    ((w, t), (e, t)),
                ]:
                    key = lod, a, z
                    edge = land.intersection(s.LineString([a, z]))
                    if edges is not None:
                        from distribution import sha

                        # Points of tangency have zero length and do not classify an edge.
                        lines = [line for line in s.get_parts(edge) if line.length]
                        signature = sha(
                            s.normalize(s.line_merge(s.MultiLineString(lines))).wkb
                        )
                        edges.append([lod, a, z, signature])
                    if key in seam:
                        counts["sharedEdges"] += 1
                        require(
                            seam.pop(key).symmetric_difference(edge).length == 0,
                            "surface seam " + str(key),
                        )
                    else:
                        seam[key] = edge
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
