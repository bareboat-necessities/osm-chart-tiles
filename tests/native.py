"""Drive the installed C++ pipeline on locally hashed miniature input files."""

import json, os, subprocess
from pathlib import Path
from xml.etree.ElementTree import Element, SubElement, tostring
import shapefile
from sources import digest, ROOT
from distribution import serial

EXE = os.environ["OSEA_TRANSLATE"]


def run(root, *args):
    cfg = root / "config"
    env = dict(
        os.environ,
        OSEA_CONFIG=str(cfg if cfg.exists() else ROOT / "config"),
        OPENBLAS_NUM_THREADS="1",
    )
    p = subprocess.run([EXE, *map(str, args)], env=env, capture_output=True, text=True)
    if p.returncode:
        raise ValueError(p.stderr)


def classify(t):
    p = subprocess.run(
        [EXE, "classify"],
        input=serial({k: v for k, v in t.items() if v is not None}),
        capture_output=True,
        check=True,
        env=dict(os.environ, OSEA_CONFIG=str(ROOT / "config")),
    )
    return json.loads(p.stdout)


def cache(root, bounds=(-1, -1, 1, 0.125), view=(0, 0, 0.5, 0.25)):
    cfg = root / "config"
    cfg.mkdir(exist_ok=True)
    for key in ("bindings", "translation"):
        (cfg / f"{key}.json").write_bytes((ROOT / f"config/{key}.json").read_bytes())
    shp = root / "shp"
    shp.mkdir(exist_ok=True)
    w, b, e, n = bounds
    with shapefile.Writer(str(shp / "land")) as f:
        f.field("id", "N")
        f.poly([[(w, b), (w, n), (e, n), (e, b), (w, b)]])
        f.record(0)
    levels = {
        k: dict(components={p.name: digest(p) for p in shp.glob("land.*")})
        for k in ("crude", "low", "medium", "high", "full")
    }
    (cfg / "basemap.json").write_bytes(serial(dict(levels=levels)))
    (cfg / "europe-v1.json").write_bytes(
        serial(dict(shoreMetres=50, regions={"test": dict(view=view)}))
    )


def window(root, paths, view=(0, 0, 0.5, 0.25), land=(-1, -1, 1, 0.125), primary=None):
    cache(root, land, view)
    inputs = [
        dict(
            file=p.name,
            sha256=digest(p),
            referencesOnly=primary is not None and i >= primary,
        )
        for i, p in enumerate(paths)
    ]
    (root / "lock.json").write_bytes(serial(dict(test=dict(inputs=inputs, view=view))))
    run(root, "windows", root, root, "test")
    return json.loads((root / "test.report.json").read_bytes())


def extract(plan, key, path, src):
    src.mkdir(exist_ok=True)
    (src / "plan.json").write_bytes(serial(plan))
    run(src, "route", src / "plan.json", key, path, src)


def build(plan, key, root, src, out, reader):
    cache(root)
    (root / "jobs.json").write_bytes(serial(plan))
    run(root, "build", root / "jobs.json", key, root, src, out, 2)
    for f in out.glob("*.osea"):
        subprocess.run([reader, f, "--verify"], check=True, capture_output=True)


def dump(reader, root, *args):
    return [
        json.loads(row)
        for file in sorted(root.glob("*.osea"))
        for row in subprocess.check_output(
            [reader, file, "--dump", *args], stderr=subprocess.DEVNULL
        ).splitlines()
    ]


def objects(root, items):
    doc = Element("osm", version="0.6")
    index = 0
    for i, (coords, tags) in enumerate(items, 1):
        ids = []
        for x, y in coords:
            index += 1
            ids.append(index)
            obj = SubElement(
                doc, "node", id=str(index), lon=str(x), lat=str(y), version="1"
            )
        if len(ids) > 1:
            obj = SubElement(doc, "way", id=str(i), version="1")
            if coords[0] == coords[-1]:
                ids[-1] = ids[0]
            for ident in ids:
                SubElement(obj, "nd", ref=str(ident))
        for k, v in tags.items():
            SubElement(obj, "tag", k=k, v=v)
    path = root / "test.osm"
    path.write_bytes(tostring(doc, encoding="utf-8"))
    return path
