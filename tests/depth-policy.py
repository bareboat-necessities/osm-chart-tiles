"""Mutate a minimal public reference without acquiring any national data."""
import hashlib
import json
from pathlib import Path
import runpy
import tempfile
from threading import Barrier
from unittest.mock import patch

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

# All three independent grids may transfer together. Completion order must
# never change source priority or allow an unverified file into the cache.

acquire_sources = runpy.run_path("tools/bathymetry.py")["acquire_sources"]
with tempfile.TemporaryDirectory() as d:
    cache = Path(d)
    grids = [dict(dataset=f"grid-{i}", url=f"https://fixture/{i}",
                  hashDomain="GMT classic NetCDF", bounds=[0,0,1/1800,1/1800])
             for i in range(3)]
    barrier = Barrier(3, timeout=10)

    def download(args, check):
        assert check and args[2] == "depth"
        barrier.wait()
        Path(args[-1]).write_bytes(args[-2].encode().ljust(1392+16,b"0"))

    for grid in grids:
        grid["sha256"] = hashlib.sha256(grid["url"].encode().ljust(1408,b"0")).hexdigest()
    with patch("subprocess.run", side_effect=download) as fetch:
        results = list(acquire_sources(cache,grids,False))
        assert [s for s,_ in results] == grids and all(p.exists() for _,p in results)
        assert list(acquire_sources(cache,grids,False)) == results
        assert fetch.call_count == 3
        grids[0]["sha256"] = "0"*64
        try:
            list(acquire_sources(cache,grids,True))
        except ValueError as error:
            assert "Unreviewed edition" in str(error)
        else:
            raise AssertionError("Accepted a changed grid")
