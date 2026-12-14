"""Freeze mutable OSM API responses for reproducible rebuilds without contributor metadata."""

import json, sys, osmium
from pathlib import Path
from sources import digest


def freeze(cache, out):
    lock = json.loads((cache / "lock.json").read_text())
    for name, reg in lock.items():
        for item in reg["inputs"]:
            if not item["url"].startswith("https://api.openstreetmap.org/"):
                continue
            source = cache / item["file"]
            if digest(source) != item["sha256"]:
                raise ValueError("snapshot mismatch")
            target = out / (source.stem + ".osm.pbf")
            with osmium.SimpleWriter(str(target), overwrite=True) as w:
                for o in osmium.FileProcessor(str(source)):
                    w.add(o.replace(user="", uid=0, changeset=0))
            item["snapshot"] = digest(target) + ".osm.pbf"
            target.replace(out / item["snapshot"])
        (cache / (name + ".lock.json")).write_text(json.dumps(reg))
    (cache / "lock.json").write_text(json.dumps(lock, indent=2, sort_keys=True))


def restore(release, cache):
    from sources import fetch

    cat = json.loads((release / "catalog.json").read_text())
    lock = cat["sources"]
    cache.mkdir(exist_ok=True, parents=True)
    for reg in lock.values():
        for item in reg["inputs"]:
            if "snapshot" in item:
                fname = item["snapshot"]
                if Path(fname).name != fname or not fname.endswith(".osm.pbf"):
                    raise ValueError("invalid source path")
                h = cat["assets"][fname]["sha256"]
                if h + ".osm.pbf" != fname or digest(release / fname) != h:
                    raise ValueError("bad snapshot")
                import shutil

                shutil.copyfile(release / fname, cache / fname)
                item.update(file=fname, sha256=h)
            else:
                if Path(item["file"]).name != item["file"]:
                    raise ValueError("invalid path")
                fetch(item, cache / item["file"])
    (cache / "lock.json").write_text(json.dumps(lock, indent=2, sort_keys=True))


if __name__ == "__main__":
    if sys.argv[1] == "freeze":
        freeze(*map(Path, sys.argv[2:]))
    elif sys.argv[1] == "restore":
        restore(*map(Path, sys.argv[2:]))
    else:
        raise SystemExit("expected freeze or restore")
