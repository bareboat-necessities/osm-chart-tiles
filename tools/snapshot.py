"""Freeze mutable OSM API responses for reproducible rebuilds without contributor metadata."""

import json, sys, osmium
from pathlib import Path
from sources import digest
from references import collect


def freeze(cache, out):
    lock = json.loads((cache / "lock.json").read_text())
    for name, reg in lock.items():
        primary = [
            cache / a["file"] for a in reg["inputs"] if not a.get("referencesOnly")
        ]
        for item in reg["inputs"]:
            source = cache / item["file"]
            if item.get("filter") == "relation-members-v1":
                if "sourceSha256" in item:
                    source = cache / item["sourceFile"]
                    if digest(source) != item["sourceSha256"]:
                        raise ValueError("changed regional reference input")
                elif digest(source) != item["sha256"]:
                    raise ValueError("regional input hash")
                target = cache / (name + "-references.osm.pbf")
                item.update(collect(primary, source, target))
                item.update(
                    sourceFile=source.name,
                    sourceSha256=digest(source),
                    sourceBytes=source.stat().st_size,
                    file=target.name,
                    sha256=digest(target),
                )
                source = target
            elif not item["url"].startswith(
                "https://api.openstreetmap.org/"
            ) and not item.get("archive"):
                continue
            elif source.suffix == ".pbf":
                with osmium.io.Reader(str(source)) as reader:
                    item["sourceDate"] = reader.header().get(
                        "osmosis_replication_timestamp"
                    )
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
