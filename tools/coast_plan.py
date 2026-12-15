"""Plan the entire coastal grid once. Every cell belongs to exactly one worker."""

import argparse
from datetime import datetime, timedelta, timezone
import json
import os
from pathlib import Path
from urllib.parse import urlsplit

from spatial import s, np, index, tiles, box
from sources import basemap, config, fetch


def coast_mask(cache, policy):
    """Full-resolution shore cells near connected marine water. No extract edges."""
    import rasterio.features
    import fiona
    from scipy.ndimage import label, maximum_filter

    w, b, e, t = policy["bounds"]
    # The coarse connectivity test suppresses inland lakes. Keep a cell of
    # tolerance for islands, narrow straits and differences between levels.
    factor = 32
    with fiona.open(cache / "shp/basemap_low.shp") as low:
        land = rasterio.features.rasterize(
            (g.geometry for g in low.filter(bbox=(w, b, e, t))),
            out_shape=((t - b) * factor, (e - w) * factor),
            transform=rasterio.Affine(1 / factor, 0, w, 0, 1 / factor, b),
            dtype="uint8",
        )
    labels, _ = label(land == 0, structure=np.ones((3, 3)))
    seeds = {
        labels[int((y - b) * factor), int((x - w) * factor)]
        for x, y in policy["seaSeeds"]
    }
    seeds.discard(0)
    marine = np.isin(labels, sorted(seeds))
    marine = marine.reshape((t - b) * 4, 8, (e - w) * 4, 8).any(axis=(1, 3)).T
    marine = maximum_filter(marine, size=3)
    path = cache / "shp/basemap_full.shp"
    mask = np.zeros_like(marine)
    # The Full file is a pinned Polygon shapefile in 1 degree sheets.
    # Every uncut sheet has four padding corners at integer latitude ±0.0005.
    # Ignore those corners, never interpret the sheet border as a shoreline.
    offsets = (
        np.memmap(path.with_suffix(".shx"), mode="r", dtype=">u4", offset=100)
        .reshape(-1, 2)[:, 0]
        .astype("i8")
        * 2
        + 8
    )
    data = np.memmap(path, mode="r", dtype="u1")
    a, h, c, d = index(path).T
    for i in np.flatnonzero((a < e) & (h < t) & (c > w) & (d > b)):
        start = offsets[i]
        count, n = np.frombuffer(data, dtype="<i4", offset=start + 36, count=2)
        vertices = np.frombuffer(
            data, dtype="<f8", offset=start + 44 + 4 * int(count), count=int(n) * 2
        ).reshape(-1, 2)
        x, y = vertices.T
        keep = (
            (x >= w)
            & (x < e)
            & (y >= b)
            & (y < t)
            & (abs(abs(y - y.round()) - 0.0005) > 1e-9)
        )
        mask[((x[keep] - w) * 4).astype(int), ((y[keep] - b) * 4).astype(int)] = True
    return np.argwhere(mask & marine) + (w * 4, b * 4)


def bounds(cell):
    x, y = cell
    return (x / 4, y / 4, (x + 1) / 4, (y + 1) / 4)


def sources(policy, idx):
    selected = {k for group in policy["sourceGroups"].values() for k in group}
    result = {}
    for f in idx["features"]:
        p = f["properties"]
        key = p["id"]
        if key not in selected:
            continue
        url = p["urls"]["pbf"]
        parts = urlsplit(url)
        if (parts.scheme, parts.netloc) != (
            "https",
            "download.geofabrik.de",
        ) or not parts.path.endswith("-latest.osm.pbf"):
            raise ValueError("unexpected source URL " + url)
        area = s.geometry.shape(f["geometry"])
        if not area.is_valid:
            area = s.make_valid(area)
        if area.is_empty or key in result:
            raise ValueError("invalid extract " + key)
        result[key] = (url, area)
    if selected != result.keys():
        raise ValueError("missing extracts " + str(selected - result.keys()))
    return result


def plan(cells, policy, idx, pilot=None, subset=False):
    src = sources(policy, idx)
    if pilot and pilot not in src:
        raise ValueError("unknown coastal source")
    keys = sorted(src)
    tree = s.STRtree([src[k][1] for k in keys])
    ctx = policy["contextDegrees"]
    work = []
    for x, y in sorted(set(map(tuple, cells))):
        cell = int(x), int(y)
        w, b, e, t = bounds(cell)
        relevant = tree.query(box(w, b, e, t), predicate="intersects")
        if not len(relevant) or (pilot and pilot not in [keys[i] for i in relevant]):
            continue
        active = sorted(
            keys[i]
            for i in tree.query(
                box(w - ctx, b - ctx, e + ctx, t + ctx), predicate="intersects"
            )
        )
        work.append([cell, active])
    if subset:
        keys = {k for _, names in work for k in names}
    return split(policy, {k: src[k][0] for k in keys}, work, pilot)


def split(policy, urls, work, pilot):
    keys = sorted(urls)
    if not work:
        raise ValueError("no coastal cells selected")
    # Keep neighbouring cells and sources together to bound transfer.
    work.sort(key=lambda a: (a[1][0], a[0][0] // 6, a[0][1] // 6, a[0]))
    size = -(-len(work) // policy["workers"]) if not pilot else 12
    jobs = {}
    for n, first in enumerate(range(0, len(work), size)):
        chunk = work[first : first + size]
        jobs[str(n)] = dict(
            cells=chunk, inputs=sorted({k for _, ks in chunk for k in ks})
        )
    used = sorted({k for job in jobs.values() for k in job["inputs"]})
    if not pilot and set(used) != set(keys):
        raise ValueError("empty sources " + str(set(keys) - set(used)))
    if max(len(jobs), len(used)) > 256:
        raise ValueError("Actions matrix overflow")
    return dict(
        policy=policy, jobs=jobs, sources={k: urls[k] for k in used}, pilot=pilot
    )


def regional(plan, size=72):
    """Independent units grouped by the exact set of padded source dependencies."""
    from collections import defaultdict

    groups = defaultdict(list)
    previous = coastal_cells() if "inlandIndexSha256" in plan else None
    for job in plan["jobs"].values():
        for cell, names in job["cells"]:
            prefix = (
                "inland-"
                if previous is not None and tuple(cell) not in previous
                else ""
            )
            groups[prefix, tuple(names)].append(cell)
    jobs = {}
    for (prefix, inputs), cells in sorted(groups.items()):
        cells.sort(key=lambda p: (p[0] // 6, p[1] // 6, p[0], p[1]))
        for i in range(0, len(cells), size):
            key = prefix + "+".join(inputs) + f"-{i // size:03}"
            jobs[key] = dict(
                inputs=list(inputs),
                cells=[[cell, list(inputs)] for cell in cells[i : i + size]],
            )
    return dict(plan, jobs=jobs)


def signature(policy):
    import hashlib

    return hashlib.sha256(
        json.dumps([policy, config("basemap")["sha256"]], sort_keys=True).encode()
    ).hexdigest()


def write_coverage(result, target):
    """Geographic config only. Group equal input sets into horizontal runs."""
    from collections import defaultdict

    groups = defaultdict(list)
    for job in result["jobs"].values():
        for (x, y), keys in job["cells"]:
            groups[tuple(keys)].append((y, x))
    doc = {
        "policySha256": signature(result["policy"]),
        "indexSha256": result["indexSha256"],
        "urls": result["sources"],
        "coverage": [],
    }
    for keys, cells in sorted(groups.items()):
        runs = []
        for y, x in sorted(cells):
            if runs and runs[-1][0] == y and runs[-1][2] == x:
                runs[-1][2] += 1
            else:
                runs.append([y, x, x + 1])
        doc["coverage"].append([list(keys), runs])
    # One row per set of inputs, keeping the quarter-degree spans together.
    lines = [json.dumps(row, separators=(",", ":")) for row in doc.pop("coverage")]
    target.write_text(
        json.dumps(doc, sort_keys=True, indent=2)[:-2]
        + ',\n  "coverage": [\n    '
        + ",\n    ".join(lines)
        + "\n  ]\n}\n"
    )


def load_grid(policy, doc, pilot):
    if signature(policy) != doc["policySha256"]:
        raise ValueError("regenerate coastal configuration")
    urls = doc["urls"]
    if set(urls) != {k for group in policy["sourceGroups"].values() for k in group}:
        raise ValueError("source configuration mismatch")
    work = []
    seen = set()
    for names, runs in doc["coverage"]:
        if not names or names != sorted(set(names)) or set(names) - urls.keys():
            raise ValueError("invalid input set")
        if pilot and pilot not in names:
            continue
        for y, start, end in runs:
            if not (-720 <= start < end <= 720 and -360 <= y < 360):
                raise ValueError("invalid coverage row")
            for x in range(start, end):
                cell = (x, y)
                if cell in seen:
                    raise ValueError("duplicate ownership")
                seen.add(cell)
                work.append([cell, names])
    result = split(policy, urls, work, pilot)
    result["indexSha256"] = doc["indexSha256"]
    return result


def inland_cells(policy):
    for view in policy["windows"].values():
        for x, y, _, _ in tiles(view):
            yield int(x * 4), int(y * 4)


def grid_rows(doc):
    for names, runs in doc["coverage"]:
        for y, start, end in runs:
            for x in range(start, end):
                yield ((x, y), names)


def coastal_cells():
    return {cell for cell, names in grid_rows(config("coast-grid-v1"))}


def pinned(policy, pilot):
    # Keep existing pack identities and source ordinals stable as coverage grows.
    coast = config("coast-grid-v1")
    inland = config("inland-grid-v1")
    extension = config("inland-v1")
    if signature(extension) != inland["policySha256"]:
        raise ValueError("regenerate inland configuration")
    all_urls = dict(coast["urls"], **inland["urls"])
    if set(all_urls) - set(coast["urls"]) != set(extension["additionalSources"]):
        raise ValueError("inland input mismatch")
    merged = dict(coast, urls=all_urls, coverage=coast["coverage"] + inland["coverage"])
    if signature(policy) != coast["policySha256"]:
        raise ValueError("regenerate coastal configuration")
    extended = dict(
        policy,
        sourceGroups=dict(
            policy["sourceGroups"], inland=extension["additionalSources"]
        ),
    )
    merged["policySha256"] = signature(extended)
    result = load_grid(extended, merged, pilot)
    result["inlandIndexSha256"] = inland["indexSha256"]
    result["inlandPolicySha256"] = inland["policySha256"]
    result["sourceOrder"] = [
        k
        for k in sorted(coast["urls"]) + sorted(extension["additionalSources"])
        if k in result["sources"]
    ]
    if not pilot and set(inland_cells(extension)) - {
        cell for cell, _ in grid_rows(merged)
    }:
        raise ValueError("missing inland window")
    return result


def inland_grid(cache, target):
    # Public-domain selection masks only. Never passed to a chart worker.
    import fiona

    policy, coast = config("inland-v1"), config("coast-v1")
    rule = policy["selection"]
    envelope = s.Polygon(rule["envelope"])
    cells = set(inland_cells(policy))
    for dataset in ("rivers_lake_centerlines", "lakes"):
        path = cache / (dataset + ".zip")
        fetch(dict(url=rule["base"] + dataset + ".zip", sha256=rule[dataset]), path)
        with fiona.open("zip://" + str(path.resolve())) as src:
            for obj in src.filter(bbox=envelope.bounds):
                prop = obj.properties
                if prop["scalerank"] > rule["maxRank"] and not {
                    prop["name"],
                    prop["name_en"],
                }.intersection(rule["also"]):
                    continue
                shape = s.geometry.shape(obj.geometry)
                if not shape.is_valid:
                    shape = s.make_valid(shape)
                shape = shape.intersection(envelope)
                if shape.is_empty:
                    continue
                shape = shape.buffer(rule["marginDegrees"])
                rects = np.array(list(tiles(shape.bounds)))
                if not len(rects):
                    continue
                s.prepare(shape)
                for x, y, _, _ in rects[s.intersects(shape, s.box(*rects.T))]:
                    cells.add((round(x * 4), round(y * 4)))
    idx = cache / "geofabrik.json"
    digest = fetch(dict(url=coast["index"], bytes=24 << 20), idx)
    groups = dict(coast["sourceGroups"], inland=policy["additionalSources"])
    result = plan(
        cells - coastal_cells(),
        dict(coast, sourceGroups=groups),
        json.loads(idx.read_bytes()),
        subset=True,
    )
    result.update(indexSha256=digest, policy=policy)
    result["sources"] = {
        k: v for k, v in result["sources"].items() if k in policy["additionalSources"]
    }
    write_coverage(result, target)


def refresh(cache, policy):
    indexfile = cache / "geofabrik.json"
    h = fetch(dict(url=policy["index"], bytes=24 << 20), indexfile, True)
    cells = coast_mask(cache, policy).tolist()
    windows = config("europe-v1")["regions"]
    for k in policy["retainWindows"]:
        cells.extend(
            [int(x * 4), int(y * 4)] for x, y, _, _ in tiles(windows[k]["view"])
        )
    result = plan(cells, policy, json.loads(indexfile.read_bytes()))
    result["indexSha256"] = h
    return result


def main(cache, out, pilot, new_grid=None):
    policy = config("coast-v1")
    cache.mkdir(parents=True, exist_ok=True)
    basemap(cache)
    if new_grid and pilot:
        raise ValueError("a pilot cannot change coverage")
    result = refresh(cache, policy) if new_grid else pinned(policy, pilot)
    windows = config("europe-v1")["regions"]
    if not pilot:
        planned = {cell for job in result["jobs"].values() for cell, _ in job["cells"]}
        for name, spec in windows.items():
            if name == "offshore":
                continue
            for x, y, _, _ in tiles(spec["view"]):
                if (int(x * 4), int(y * 4)) not in planned:
                    raise ValueError("would lose previous coverage at " + name)
    if new_grid:
        temporary = new_grid.with_suffix(".tmp")
        write_coverage(result, temporary)
        temporary.replace(new_grid)
    # All extract jobs (including retries) request one completed daily split.
    day = (datetime.now(timezone.utc).date() - timedelta(days=2)).strftime("%y%m%d")
    result["sources"] = {
        k: url.replace("-latest.osm.pbf", "-" + day + ".osm.pbf")
        for k, url in result["sources"].items()
    }
    out.write_text(json.dumps(result, sort_keys=True))
    print(
        len(result["sources"]),
        "extracts",
        len(result["jobs"]),
        "jobs",
        sum(len(v["cells"]) for v in result["jobs"].values()),
        "tiles",
    )
    if "GITHUB_OUTPUT" in os.environ:
        with open(os.environ["GITHUB_OUTPUT"], "a") as f:
            # Start the larger extracts first to limit the idle tail of the matrix.
            heavy = [
                "northwestern-fed-district",
                "england",
                "sweden",
                "netherlands",
                "finland",
                "volga-fed-district",
                "central-fed-district",
                "turkey",
                "ukraine",
                "nord-est",
                "niedersachsen",
                "scotland",
            ]
            order = sorted(
                result["sources"],
                key=lambda k: heavy.index(k) if k in heavy else len(heavy),
            )
            print("inputs=" + json.dumps(order), file=f)
            matrix = [
                dict(id=k, pattern="pbf-@(" + "|".join(v["inputs"]) + ")")
                for k, v in result["jobs"].items()
            ]
            print("workers=" + json.dumps(matrix), file=f)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("cache", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--pilot")
    parser.add_argument("--write-grid", type=Path)
    parser.add_argument("--inland", action="store_true")
    args = parser.parse_args()
    if args.inland:
        inland_grid(args.cache, args.output)
    else:
        main(args.cache, args.output, args.pilot, args.write_grid)
