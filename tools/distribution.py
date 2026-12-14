"""Local assembler, release validator and bounded whole-pack client."""

import os, argparse, hashlib, json, subprocess, tempfile, time, shutil
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
from sources import digest, config, fetch
from spatial import tile_id, tiles

BASE = "https://github.com/bareboat-necessities/osm-chart-tiles/releases/download/tiles-europe-v1/"
MAX = 128 << 20


def serial(x):
    return (
        json.dumps(x, sort_keys=True, ensure_ascii=False, separators=(",", ":")) + "\n"
    ).encode()


def sha(data):
    return hashlib.sha256(data).hexdigest()


def put(out, name, data):
    path = out / name
    tmp = path.with_suffix(".part")
    tmp.write_bytes(data)
    tmp.replace(path)
    return path


def assemble(src, out, names, target=64 << 20):
    if not 0 < target <= MAX:
        raise ValueError("invalid pack capacity")
    out.mkdir(parents=True, exist_ok=True)
    catalog = template()
    plan = config("europe-v1")
    asset = catalog["assets"]

    def add(name, data):
        put(out, name, data)
        asset[name] = dict(sha256=sha(data), bytes=len(data), url=BASE + name)

    reports = {}
    for name in sorted(plan["regions"]):
        if name not in names:
            catalog["availability"][name] = "unbuilt"
            continue
        reg = json.loads((src / f"{name}.region.json").read_text())
        if reg["step"] != catalog["grid"] or reg["region"] != name:
            raise ValueError("region identity")
        if reg["bathymetry"]:
            catalog["bathymetry"] = config("etopo")
        expected = {tile_id(b) + ".osea" for b in tiles(plan["regions"][name]["view"])}
        if {t["id"] for t in reg["tiles"]} != expected:
            raise ValueError("incomplete region")
        catalog["availability"][name] = (
            "available"
            if any(t["features"] for t in reg["tiles"])
            else "empty-nautical"
        )
        for item in reg["sources"]["inputs"]:
            if "snapshot" in item:
                key = item["snapshot"]
                if Path(key).name != key:
                    raise ValueError("snapshot name")
                add(key, (src / key).read_bytes())
        catalog["sources"][name] = reg["sources"]
        catalog["tiles"].extend(reg["tiles"])
        reports[name] = json.loads((src / f"{name}.report.json").read_text())
    if not reports:
        raise ValueError("no built regions")
    pack_files(src, out, catalog, target)
    # Measurements vary on every machine. They are detached from reproducible content.
    stable = {
        name: {k: v for k, v in record.items() if k not in ("seconds", "peakKiB")}
        for name, record in reports.items()
    }
    return finish(out, catalog, stable)


def template():
    plan = config("europe-v1")
    return dict(
        format=1,
        generatorRevision=os.environ.get("GITHUB_SHA"),
        schema=1,
        extensions=1,
        scamin=1,
        mapping=2,
        grid=plan["step"],
        basemap=config("basemap"),
        attribution="© OpenStreetMap contributors, ODbL 1.0 https://www.openstreetmap.org/copyright • OpenSeaMap • OpenCPN OSMSHP",
        availability={},
        tiles=[],
        assets={},
        sources={},
        compression={"codec": "zstd", "maxWindow": 8 << 20},
        profile="Community regional preview. Not for navigation. Final S-101 2.1.0 FC verification pending.",
        outside="unavailable",
        thematicCoverage="sources[region].view is the OSM sample window. Surface-only elsewhere within each tile. Crossing objects may extend beyond samples.",
        targetFC="2.1.0",
        fcVerified=False,
        bindingIndex=digest(
            Path(__file__).resolve().parents[1] / "config/bindings.json"
        ),
        regions=plan["regions"],
    )


def pack_files(src, out, catalog, target=64 << 20, consume=False):
    def add(name, data):
        put(out, name, data)
        catalog["assets"][name] = dict(
            sha256=sha(data), bytes=len(data), url=BASE + name
        )

    buf = bytearray()
    pending = []

    def flush():
        if not buf:
            return
        filename = sha(buf) + ".pack"
        add(filename, buf)
        for t in pending:
            t.update(pack=filename, url=BASE + filename)
        buf.clear()
        pending.clear()

    for tile in catalog["tiles"]:
        data = (src / tile["id"]).read_bytes()
        if (
            sha(data) != tile["sha256"]
            or len(data) != tile["length"]
            or len(data) > target
        ):
            raise ValueError("tile digest or length")
        if len(buf) + len(data) > target:
            flush()
        tile["offset"] = len(buf)
        pending.append(tile)
        buf.extend(data)
        if consume:
            (src / tile["id"]).unlink()
    flush()


def finish(out, catalog, stable):
    def add(name, data):
        put(out, name, data)
        catalog["assets"][name] = dict(
            sha256=sha(data), bytes=len(data), url=BASE + name
        )

    data = serial(stable)
    add(sha(data) + ".preservation.json", data)
    catalog["generation"] = sha(serial(catalog))
    data = serial(catalog)
    put(out, sha(data) + ".catalog.json", data)
    put(out, "catalog.json", data)
    return catalog


def validate(root, catalog, exe=None, packs_only=False, *, retained=None):
    # Only the release coordinator can supply a verified remote baseline.
    # Local installs always read and hash every selected slice.
    old = {t["id"]: t for t in retained["tiles"]} if retained else {}

    def reused(name):
        a = retained["assets"].get(name) if retained else None
        return a and all(
            a[k] == catalog["assets"][name][k] for k in ("url", "bytes", "sha256")
        )

    if (
        any(catalog[k] != 1 for k in ("format", "schema", "extensions"))
        or catalog["grid"] != 0.25
    ):
        raise ValueError("unsupported catalog")
    c = dict(catalog)
    generation = c.pop("generation")
    if sha(serial(c)) != generation:
        raise ValueError("generation mismatch")
    for name, a in c["assets"].items():
        if (
            name
            not in (
                a["sha256"] + ".pack",
                a["sha256"] + ".preservation.json",
                a["sha256"] + ".measurements.json",
                a["sha256"] + ".preview.png",
                a["sha256"] + ".osm.pbf",
            )
            or a["url"] != BASE + name
        ):
            raise ValueError("asset name")
        if reused(name) or (packs_only and not name.endswith(".pack")):
            continue
        if (
            a["bytes"] > MAX
            or (root / name).stat().st_size != a["bytes"]
            or digest(root / name) != a["sha256"]
        ):
            raise ValueError("bad asset")
    seen = set()
    intervals = {}
    for t in c["tiles"]:
        b = t["bounds"]
        p = t["pack"]
        if (
            t["id"] != tile_id(b) + ".osea"
            or t["id"] in seen
            or len(b) != 4
            or b[2] != b[0] + 0.25
            or b[3] != b[1] + 0.25
            or not (-180 <= b[0] < b[2] <= 180 and -90 <= b[1] < b[3] <= 90)
            or [b] != [list(x) for x in tiles(b, c["grid"])]
        ):
            raise ValueError("overlapping grid")
        if (
            p not in c["assets"]
            or not p.endswith(".pack")
            or type(t["offset"]) is not int
            or type(t["length"]) is not int
            or t["offset"] < 0
            or not 0 < t["length"] <= MAX
            or t["offset"] + t["length"] > c["assets"][p]["bytes"]
        ):
            raise ValueError("invalid extent")
        prev = old.get(t["id"])
        if not (
            reused(p)
            and prev
            and all(
                t[k] == prev[k]
                for k in ("pack", "offset", "length", "sha256", "bounds")
            )
        ):
            with (root / p).open("rb") as f:
                f.seek(t["offset"])
                if sha(f.read(t["length"])) != t["sha256"]:
                    raise ValueError("tile digest")
        intervals.setdefault(p, []).append((t["offset"], t["length"]))
        seen.add(t["id"])
    for name, asset in c["assets"].items():
        if not name.endswith(".pack"):
            continue
        if name not in intervals:
            raise ValueError("unreferenced pack")
        end = 0
        gaps = []
        for start, length in sorted(intervals[name]):
            if start < end:
                raise ValueError("overlapping pack slices")
            if start > end:
                gaps.append([end, start - end])
            end = start + length
        if end < asset["bytes"]:
            gaps.append([end, asset["bytes"] - end])
        if gaps != asset.get("unused", []):
            raise ValueError("unaccounted pack bytes")
    if exe:
        subprocess.run(
            [
                str(exe),
                str(root / "catalog.json"),
                "--catalog-only" if retained else "--verify",
            ],
            check=True,
        )


def install(root, downloader=fetch, packs_only=False):
    root.mkdir(parents=True, exist_ok=True)
    errors = []
    for entry in ("catalog.json", "previous.json"):
        try:
            with tempfile.TemporaryDirectory(dir=root) as tmp:
                p = Path(tmp)
                downloader({"url": BASE + entry, "bytes": 32 << 20}, p / "catalog.json")
                c = json.loads((p / "catalog.json").read_bytes())
                if len(c["assets"]) > 1000:
                    raise ValueError("too many catalog assets")
                names = [
                    k for k in c["assets"] if not packs_only or k.endswith(".pack")
                ]

                def get(name):
                    a = c["assets"][name]
                    if (
                        Path(name).name != name
                        or a["url"] != BASE + name
                        or not 0 < a["bytes"] <= MAX
                    ):
                        raise ValueError("asset bounds")
                    if (root / name).exists() and digest(root / name) == a["sha256"]:
                        (p / name).hardlink_to(root / name)
                    else:
                        downloader(a, p / name)

                with ThreadPoolExecutor(max_workers=3) as pool:
                    list(pool.map(get, names))
                validate(p, c, packs_only=packs_only)
                for name in names:
                    (p / name).replace(root / name)
                (p / "catalog.json").replace(root / "catalog.json")
                return c
        except (
            OSError,
            KeyError,
            IndexError,
            TypeError,
            ValueError,
            subprocess.CalledProcessError,
        ) as e:
            errors.append(str(e))
    raise ValueError("no verified update: " + str(errors))


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("root", type=Path)
    p.add_argument("--from-dir", type=Path)
    p.add_argument("--packs-only", action="store_true")
    p.add_argument("--regions", nargs="+")
    p.add_argument("--reader", type=Path, default=Path("build/osea-inspect"))
    a = p.parse_args()
    if a.from_dir:
        c = assemble(a.from_dir, a.root, a.regions or config("europe-v1")["regions"])
        validate(a.root, c, a.reader)
    else:
        c = install(a.root, packs_only=a.packs_only)
    print(c["generation"], len(c["tiles"]), "tiles", len(c["assets"]), "assets")
