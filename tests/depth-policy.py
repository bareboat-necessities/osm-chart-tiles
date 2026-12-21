"""Mutate a minimal public reference without acquiring any national data."""
import hashlib
import json
from pathlib import Path
import runpy
import tempfile

verify = runpy.run_path("tools/check-depth.py")["verify"]
registry = json.loads(Path("config/bathymetry.json").read_text())
with tempfile.TemporaryDirectory() as d:
    path = Path(d)/"catalog.json"
    raw = b"test digest"
    sha = hashlib.sha256(raw).hexdigest()
    pack = Path(d)/(sha+".depth.pack")
    pack.write_bytes(raw)
    sources = {s["dataset"]:dict(s,processingSha256=sha) for s in registry
               if s["dataset"] in ("ga-australia-2026","ga-perth-2026")}
    ref = dict(sha256=sha,bytes=len(raw),sources={key:"MSL" for key in sources})
    tile = {"id":"b3_1150000000_-325000000.osea","pack":"a","depth":ref}
    catalog = dict(tiles=[tile],assets={"a":{"band":3}},bands=[{},{},{"grid":1.25}],hydrography=sources)

    def check(passes):
        path.write_text(json.dumps(catalog))
        try:
            verify("australia",path,True)
        except (KeyError,ValueError):
            if passes:
                raise
        else:
            if not passes:
                raise AssertionError("Accepted unauthorized or corrupt supplement")

    check(True)
    for obj,key,value in [(catalog,"localEvaluation",True),(ref,"source","RWS"),
                          (ref["sources"],"ga-perth-2026","LAT"),
                          (sources["ga-australia-2026"],"sha256",sha),
                          (tile,"id","b3_1400000000_350000000.osea")]:
        before = obj.copy()
        obj[key] = value
        check(False)
        obj.clear()
        obj.update(before)
    pack.write_bytes(b"test digesT")
    check(False)
