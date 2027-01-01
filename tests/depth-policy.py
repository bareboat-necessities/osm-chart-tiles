# Copyright (c) 2026 Mikhail Grushinskiy
"""Mutate a minimal public reference without acquiring any national data."""
import hashlib
import json
import os
from pathlib import Path
import runpy
import subprocess
import tempfile
from threading import Barrier
from unittest.mock import Mock, patch

verify = runpy.run_path("tools/check-depth.py")["verify"]
registry = json.loads(Path("config/bathymetry.json").read_text())
# Zooming in adds detail. A source that draws a contour on one chart must draw
# it on every finer chart it supplies, or the line disappears at that scale.
for source in registry:
    drawn = set()
    for band, levels in enumerate(source["bands"], 1):
        missing = sorted(drawn - set(levels)) if levels else []
        assert not missing, f"{source['dataset']} loses {missing} m on band {band}"
        assert levels == sorted(set(levels)), f"{source['dataset']} band {band} levels"
        drawn.update(levels)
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
    # Historical inventory can establish a coverage floor after an edition
    # change, but the same stale header must never authorize a new release.
    key = sha+".pack"
    prior = dict(catalog, format=7, schema=7, profile="Not for navigation",
        attribution="© OpenStreetMap contributors, ODbL 1.0 https://www.openstreetmap.org/copyright",
        assets={key:dict(band=3,sha256=sha,bytes=10,
            url="https://github.com/bareboat-necessities/osm-chart-tiles/releases/download/tiles-australia-v7-s45-e105/"+key)},
        tiles=[dict(tile,pack=key)])
    def policy(command, passes):
        path.write_text(json.dumps(prior))
        result = subprocess.run(["bash","-c",'OSEA_MARKET=australia; source tools/release.sh; "$1" "$2"',
                                 "test",command,path],capture_output=True,text=True)
        assert (result.returncode==0)==passes, result.stderr
    policy("public_assets",True)
    prior["hydrography"] = json.loads(json.dumps(sources))
    prior["hydrography"]["ga-australia-2026"]["edition"] = "prior edition"
    policy("public_inventory",True)
    policy("public_assets",False)
    for field,value in (("sha256","../unsafe"),("bytes",0),("bytes",4194305)):
        prior["tiles"][0]["depth"] = dict(ref, **{field:value})
        policy("public_inventory",False)
    prior["tiles"][0]["depth"] = ref
    prior["tiles"][0]["pack"] = "unknown.pack"
    policy("public_inventory",False)
    pack.write_bytes(b"test digesT")
    check(False)

# The European raster path must neither displace the three HE622 cells
# nor admit unreviewed sources even if their hashes are well formed.
import copy
survey = json.loads(Path("tests/fixtures/he622-headers.json").read_text())
with tempfile.TemporaryDirectory() as d:
    path=Path(d)/"europe.json"
    rows=runpy.run_path("tools/check-depth.py")["HE622"]
    tiles=[dict(id=key,pack="a",depth=dict(source=value,datum="MSL",bytes=30,sha256=sha))
           for key,value in rows.items()]
    base=dict(tiles=tiles,assets={"a":{"band":4}},bands=[{},{},{},{"grid":0.25}],hydrography=survey)

    def attempt(data,passes):
        path.write_text(json.dumps(data))
        try:
            verify("europe",path)
        except (ValueError,KeyError):
            if passes:
                raise
        else:
            if not passes:
                raise AssertionError("European source policy bypass")

    attempt(base,True)
    for key in ("de-baw-trave-2023","de-bsh-baltic-10m","de-bsh-north-50m","de-bsh-baltic-50m","nl-rws-zd-zuid-nap","nl-rws-zd-zeetoegangsgeul-rotterdam-lat","no-bergen","fi-syke","emodnet-stockholm","de-fehmarn-l13","es-socib-cala-millor"):
        s=next(x for x in registry if x["dataset"]==key)
        t=copy.deepcopy(base)
        band=4
        step=1.25 if band==3 else 0.25
        x,y=[int((v//step)*step*1e7) for v in s["bounds"][:2]]
        t["bands"][band-1]["grid"]=step
        t["assets"]["b"]={"band":band}
        t["hydrography"][key]=dict(s,processingSha256=sha)
        t["tiles"].append(dict(id=f"b{band}_{x}_{y}.osea",pack="b",
                            depth=dict(source=key,datum=s["datum"],bytes=64,sha256=sha)))
        attempt(t,True)
        bad=copy.deepcopy(t)
        bad["hydrography"][key]["localOnly"]=True
        attempt(bad,False)
        bad=copy.deepcopy(t)
        bad["hydrography"][key]["navigationSuitable"]=True
        attempt(bad,False)
        bad=copy.deepcopy(t)
        bad["tiles"][-1]["depth"]["datum"]="invented"
        attempt(bad,False)
        bad=copy.deepcopy(t)
        bad["hydrography"][key]["restrictions"]="unrestricted"
        attempt(bad,False)
        if key == "no-bergen":
            # The first model release must match the old geography and all
            # survey references. Changed pack or survey bytes are fatal.
            prior = copy.deepcopy(t)
            del prior["hydrography"][key], prior["tiles"][-1]["depth"]
            original = Path(d)/"surveys.json"
            prior.update(sourceCatalogSHA256=sha, passagePolicy=2)
            original.write_text(json.dumps(prior))
            t.update(sourceCatalogSHA256=sha, passagePolicy=2)
            def compare(candidate, passes):
                path.write_text(json.dumps(candidate))
                result = subprocess.run(["bash", "-c",
                    'source tools/release.sh; compare_bands "$1" "$2" "$1"',
                    "test", original, path], env=dict(os.environ, OSEA_MARKET="europe"))
                assert (result.returncode == 0) == passes
            compare(t, True)
            for target in ("geography", "survey"):
                changed = copy.deepcopy(t)
                row = changed["tiles"][0]
                if target == "survey":
                    row = row["depth"]
                row["sha256"] = "0"*64
                compare(changed, False)
        t["tiles"].pop(0)
        attempt(t,False)
    base["hydrography"]["PANGAEA.972152"]["datum"]="LAT"
    attempt(base,False)

# A second job must not observe shared staging files mid-write. Verify
# acquisition order independence (same path twice) and release on failure.
from argparse import Namespace

# Publication checks alone are too late. Ineligible or disabled data must
# never enter the shared download queue, including the parallel GMT path.
generate = runpy.run_path("tools/bathymetry.py")["generate"]
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    args = Namespace(cache=root, market="europe", refresh=False, local_evaluation=False)
    def queued(**flags):
        queue = Mock(return_value=[])
        with patch.dict(os.environ, flags, clear=True), patch.dict(generate.__globals__, acquire_sources=queue):
            generate(args, root)
        return {s["dataset"] for s in queue.call_args.args[1]}
    standard = queued()
    assert standard == {s["dataset"] for s in registry if s["region"]=="europe"
                        and s["redistribution"]=="approved" and not s.get("localOnly")}
    assert "fi-syke" in standard and "no-oslo" in standard
    assert "emodnet-stockholm" in standard and "es-socib-cala-millor" in standard
    bsh = [s for s in registry if s["switch"]=="DE_BSH"]
    assert len(bsh)==2 and len({s["rasterSha256"] for s in bsh})==2
    assert all(s["validFootprint"] and s["datum"]=="DHHN2016 (EPSG:7837)" for s in bsh)
    assert standard - queued(OSEA_ENABLE_DE_BSH="OFF")=={s["dataset"] for s in bsh}
    assert standard - queued(OSEA_ENABLE_DE_BSH_BALTIC_10M="OFF")=={"de-bsh-baltic-10m"}
    assert standard - queued(OSEA_ENABLE_EU_TRILAWATT="OFF")=={s["dataset"] for s in registry if s["switch"]=="EU_TRILAWATT"}
    for switch in ("IE_INFOMAR", "FR_SHOM", "EMODNET_HR"):
        admitted = [s for s in registry if s["switch"]==switch]
        assert admitted and all(s["validFootprint"] and not s["navigationSuitable"] for s in admitted)
        assert standard - queued(**{"OSEA_ENABLE_"+switch:"OFF"}) == {s["dataset"] for s in admitted}
    grids = [s for s in registry if s["switch"]=="NL_RWS_GRIDS"]
    assert len(grids)==5 and {s["datum"] for s in grids}=={"NAP","LAT"}
    assert standard - queued(OSEA_ENABLE_NL_RWS_GRIDS="OFF")=={s["dataset"] for s in grids}
    for i,s in enumerate(grids):
        assert "Not for navigation" in s["restrictions"] and not s["navigationSuitable"]
        x,y,e,n=s["bounds"]
        for other in grids[:i]:
            a,b,c,d=other["bounds"]
            assert max(x,a)>=min(e,c) or max(y,b)>=min(n,d)
    assert queued(OSEA_ENABLE_DE_BSH="OFF", OSEA_ENABLE_DE_BSH_BALTIC_10M="OFF", OSEA_ENABLE_DE_BAW_TRAVE="OFF", OSEA_ENABLE_EU_TRILAWATT="OFF", OSEA_ENABLE_NL_RWS_GRIDS="OFF", OSEA_ENABLE_DEPTH_CONTOURS="OFF", OSEA_ENABLE_NO_KARTVERKET="OFF",
                  OSEA_ENABLE_EMODNET="OFF", OSEA_ENABLE_ES_SOCIB="OFF", OSEA_ENABLE_IE_INFOMAR="OFF", OSEA_ENABLE_FR_SHOM="OFF", OSEA_ENABLE_EMODNET_HR="OFF",
                  OSEA_ENABLE_DE_FEHMARN="OFF", OSEA_ENABLE_GMRT="OFF", OSEA_ENABLE_UK_JNCC="OFF") == {"gebco-2026-europe"}
    args.local_evaluation = True
    assert "emodnet-stockholm" in queued()

    args.market = "australia"
    args.local_evaluation = False
    standard = queued()
    ausseabed = [s for s in registry if s["switch"] == "AU_AUSSEABED"]
    assert standard - queued(OSEA_ENABLE_AU_AUSSEABED="OFF") == {
        s["dataset"] for s in ausseabed
    }
    carnarvon = [s for s in ausseabed
                 if s["dataset"].startswith("au-carnarvon-shelf-2008-")]
    assert len(carnarvon) == 6
    assert len({s["sha256"] for s in carnarvon}) == 1
    assert len({s["member"] for s in carnarvon}) == 6
    assert len({s["rasterSha256"] for s in carnarvon}) == 6
    assert all(s["datum"].startswith("MSL") and s["validFootprint"] and
               s["nativeResolutionMetres"] == 3 and
               "No soundings" in s["changes"] for s in carnarvon)
    nsw = [s for s in ausseabed if s["dataset"].startswith("au-nsw-")]
    assert len(nsw) == 5 and {s["datum"] for s in nsw} == {"AHD"}
    assert sum("xyzFile" in s for s in nsw) == 4
    assert all(s["validFootprint"] and not s["navigationSuitable"] and
               "soundings" in s["changes"].lower() for s in nsw)
    victoria = next(s for s in ausseabed
                    if s["dataset"] == "au-victoria-nearshore-2008-2009")
    assert victoria["datum"] == "Unverified source vertical reference"
    assert victoria["horizontalDatum"] == "EPSG:3111"
    assert victoria["resolutionMetres"] == 20 and victoria["validFootprint"]
    assert victoria["archiveRaster"]["driver"] == "AIG"
    assert victoria["bands"] == [[], [], [10,20,30], [5,10,15,20,30]]
    assert "without vertical conversion" in victoria["changes"]
    csiro = [s for s in ausseabed
             if s["dataset"].startswith("au-csiro-estuary-")]
    assert len(csiro) == 6
    assert {s["dataset"] for s in csiro} == {
        "au-csiro-estuary-brisbane-moreton-2025",
        "au-csiro-estuary-gold-coast-2025",
        "au-csiro-estuary-whitsundays-2025",
        "au-csiro-estuary-mackay-2025",
        "au-csiro-estuary-townsville-2025",
        "au-csiro-estuary-cairns-2025",
    }
    assert len({s["sha256"] for s in csiro}) == len(csiro)
    assert len({s["rasterSha256"] for s in csiro}) == len(csiro)
    for s in csiro:
        spec = s["csiroEstuaryWindow"]
        assert s["doi"] == "https://doi.org/10.25919/1xzm-pw88"
        assert s["datum"] == "AVWS (EPSG:9458)"
        assert s["horizontalDatum"] == "GDA2020 / Australian Albers (EPSG:9473)"
        assert s["hashDomain"] == "north-first filtered CSIRO float32le"
        assert s["nativeResolutionMetres"] == 5
        assert s["effectiveResolutionMetres"] == 20
        assert s["bands"] == [[], [], [10,20,30,50], [3,5,10,15,20,30,50]]
        assert spec["allowedFlags"] == [1,2,3,4,5]
        assert sum(spec["flagCounts"]) == spec["projectedWindow"][2] * spec["projectedWindow"][3]
        assert all(0 <= negative <= total for negative,total in
                   zip(spec["negativeFlagCounts"], spec["flagCounts"]))
        assert set(spec["allowedFlags"]).isdisjoint({0,6,7})
        assert s["validFootprint"] and not s["navigationSuitable"]
        assert "exclude interpolation" in s["changes"]
        assert "No soundings" in s["changes"]

if os.name == "posix":
    import fcntl
    import sys

    main = runpy.run_path("tools/bathymetry.py")["main"]
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        for directory in (root/"blocks", root):
            def probe(args, work):
                for folder in {args.cache, args.catalog.parent}:
                    fd = os.open(folder, os.O_RDONLY | os.O_DIRECTORY)
                    try:
                        try:
                            fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
                        except BlockingIOError:
                            continue
                        raise AssertionError("Unprotected depth staging directory")
                    finally:
                        os.close(fd)
                raise RuntimeError("Simulated interrupted job")

            argv = ["bathymetry.py", "europe", str(root/"test.json"), "--cache", str(directory)]
            with patch.object(sys, "argv", argv), patch.dict(main.__globals__, generate=probe):
                try:
                    main(root)
                except RuntimeError as exc:
                    assert str(exc) == "Simulated interrupted job"
                else:
                    raise AssertionError("Depth generation did not run")
            for folder in {root, directory}:
                fd = os.open(folder, os.O_RDONLY | os.O_DIRECTORY)
                try:
                    fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
                finally:
                    os.close(fd)

# All three independent grids may transfer together. Completion order must
# never change source priority or allow an unverified file into the cache.

# Registered here because a CMake change would rebuild every chart cell.
runpy.run_path("tests/depth-cache.py")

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

# Changing a rolling URL's pinned edition must never read the previous
# edition from a restored cache or replace a good file on a failed check.
acquire = generate.__globals__["acquire"]
with tempfile.TemporaryDirectory() as d:
    cache = Path(d)
    raw = b"reviewed"
    spec = dict(dataset="fixture", url="https://fixture.invalid/input",
                rollingUrl=True, hashDomain="GeoTIFF", sha256=hashlib.sha256(raw).hexdigest())
    def transfer(args, check):
        assert check
        Path(args[-1]).write_bytes(raw)
    with patch("subprocess.run", side_effect=transfer) as fetch:
        first = acquire(cache, spec, False)
        assert acquire(cache, spec, False) == first and fetch.call_count == 1
        try:
            acquire(cache, dict(spec,sha256="a"*64), False)
        except ValueError as error:
            assert "Unreviewed edition" in str(error)
        else:
            raise AssertionError("Accepted a changed grid")
        assert fetch.call_count == 2 and first.read_bytes() == raw

# No network or national rasters required. Some reader-only hosts lack GDAL.
try:
    from osgeo import gdal, osr
except ImportError:
    pass
else:
    with tempfile.TemporaryDirectory() as d:
        validate = generate.__globals__["validate"]
        path = Path(d)/"subset.tif"
        ds = gdal.GetDriverByName("GTiff").Create(str(path),3,2,1,gdal.GDT_Float32)
        crs = osr.SpatialReference()
        crs.ImportFromEPSG(28992)
        ds.SetSpatialRef(crs)
        ds.SetGeoTransform([100,1,0,200,0,-1])
        ds.GetRasterBand(1).SetNoDataValue(-9999)
        ds.GetRasterBand(1).Fill(0)
        ds = None
        record = dict(dataset="fixture", hashDomain="north-first elevation float32le",
                      bounds=[0,0,1,1], horizontalDatum="EPSG:28992",noData=-9999,
                      projectedWindow=[100,200,3,2],sha256=hashlib.sha256(bytes(24)).hexdigest())
        validate(path,record)
        for change in [dict(projectedWindow=[101,200,3,2]), dict(noData=0),
                       dict(horizontalDatum="EPSG:4326"),dict(sha256="b"*64)]:
            try:
                validate(path,dict(record,**change))
            except ValueError:
                continue
            raise AssertionError("Accepted a shifted or altered elevation window")
        # Same samples, georeference and NoData, but a second validity plane
        # could silently remove all coverage during GDALReprojectImage.
        with runpy.run_path("tools/bathymetry.py")["gdal_options"](gdal, {"GDAL_TIFF_INTERNAL_MASK":"YES"}):
            ds = gdal.Open(str(path),gdal.GA_Update)
            ds.CreateMaskBand(gdal.GMF_PER_DATASET)
            ds.GetRasterBand(1).GetMaskBand().Fill(0)
            ds = None
        try:
            validate(path,record)
        except ValueError as error:
            assert "projected elevation window" in str(error)
        else:
            raise AssertionError("Accepted an unpinned projected validity mask")

    with tempfile.TemporaryDirectory() as d:
        import numpy as np
        path = Path(d)/"geographic.tif"
        ds = gdal.GetDriverByName("GTiff").Create(str(path),3,2,1,gdal.GDT_Float32)
        crs = osr.SpatialReference()
        crs.ImportFromEPSG(4326)
        ds.SetSpatialRef(crs)
        gt = [-6.5,.001,0,53.5,0,-.001]
        ds.SetGeoTransform(gt)
        samples = np.array([[-5,0,-20],[-10,1,-15]],dtype="<f4")
        ds.GetRasterBand(1).WriteArray(samples)
        ds = None
        record = dict(dataset="geographic-fixture",hashDomain="north-first geographic elevation float32le",
                      noData=0,bounds=[-6.5,53.498,-6.497,53.5],geographicGrid=gt+[3,2],
                      sha256=hashlib.sha256(samples.tobytes()).hexdigest())
        validate(path,record)
        for change in (dict(geographicGrid=[-6.49]+gt[1:]+[3,2]),
                       dict(noData=-9999),dict(sha256="a"*64)):
            try:
                validate(path,dict(record,**change))
            except ValueError:
                continue
            raise AssertionError("Accepted altered geographic export")
        ds = gdal.Open(str(path),gdal.GA_Update)
        ds.GetRasterBand(1).SetNoDataValue(0)
        ds = None
        try:
            validate(path,record)
        except ValueError:
            pass
        else:
            raise AssertionError("Accepted unpinned geographic validity metadata")

# The canonical LAT sample-plane hash does not cover GDAL's NoData metadata.
# Simulate identical samples with changed or missing NoData, which must fail
# before any unreviewed mask can reach reprojection.
import sys
from types import ModuleType
validate = runpy.run_path("tools/bathymetry.py")["validate"]
record = next(s for s in registry if s["dataset"] == "emodnet-stockholm").copy()
record.update(bounds=[0,0,1/960,1/960],sha256=hashlib.sha256(b"sample").hexdigest())
gdal = Mock(GDT_Float32=6)
ds = gdal.Open.return_value
ds.RasterXSize = ds.RasterYSize = ds.RasterCount = 1
ds.GetMetadataItem.return_value = "EPSG:4326"
ds.GetGeoTransform.return_value = (0,1/960,0,1/960,0,-1/960)
band = ds.GetRasterBand.return_value
band.DataType = gdal.GDT_Float32
band.GetMetadataItem.return_value = "Elevation relative to Lowest Astronomical Tide datum"
band.GetUnitType.return_value = "m"
band.ReadAsArray.return_value.astype.return_value.tobytes.return_value = b"sample"
osgeo = ModuleType("osgeo")
osgeo.gdal = gdal
with patch.dict(sys.modules, {"osgeo":osgeo}):
    for marker in (float("nan"), None, -9999.0, 0.0):
        band.GetNoDataValue.return_value = marker
        try:
            validate(Path("unused.nc"),record)
        except ValueError:
            assert marker is None or marker == marker
        else:
            assert marker != marker

# The two grids share a single download but have independent member hashes.
import zipfile
with tempfile.TemporaryDirectory() as d:
    cache = Path(d)
    archive = cache / "fixture.zip"
    with zipfile.ZipFile(archive,"w") as z:
        for record in bsh:
            z.writestr(record["member"],record["dataset"].encode())
    raw = archive.read_bytes()
    specs = [dict(s,sha256=hashlib.sha256(raw).hexdigest(),
                  rasterSha256=hashlib.sha256(s["dataset"].encode()).hexdigest()) for s in bsh]
    with patch("subprocess.run",side_effect=lambda cmd,**kw: Path(cmd[-1]).write_bytes(raw)) as fetch:
        results = list(acquire_sources(cache,specs,True))
        assert fetch.call_count==1
        assert all(p.read_text()==s["dataset"] for s,p in results)
        assert list(acquire_sources(cache,specs,False))==results and fetch.call_count==1
        results[-1][1].write_bytes(b"changed")
        try:
            list(acquire_sources(cache,specs,False))
        except ValueError as error:
            assert "Corrupt cached GeoTIFF" in str(error)
        else:
            raise AssertionError("Accepted changed archive member")

# Adding a masked grid must reclip the existing mosaic even when a third
# dataset only shares a tile outside the mask. Keep survey tiles intact.
affected = generate.__globals__["affected_sources"]
sources = [dict(dataset=k,kind="modeled") for k in ("fine","lat","strip","distant")]
sources[0].update(validFootprint=True,bounds=[0,0,0.25,0.25],bands=[[],[],[],[5]])
headers = {s["dataset"]:s.copy() for s in sources[1:]}
headers["survey"] = dict(kind="survey")
live = dict(hydrography=headers,assets={"a":{"band":4}},bands=[{},{},{},{"grid":0.25}],
            tiles=[dict(id="b4_0_0.osea",pack="a",depth=dict(source="lat")),
                   dict(id="b4_2500000_0.osea",pack="a",depth=dict(sources={"lat":"LAT","strip":"MSL"})),
                   dict(id="b4_5000000_0.osea",pack="a",depth=dict(source="distant")),
                   dict(id="b4_0_2500000.osea",pack="a",depth=dict(source="survey"))])
assert affected(sources,live)==(sources[:3],["lat","strip"])
try:
    affected(sources[:2],live)
except ValueError:
    pass
else:
    raise AssertionError("Incomplete set of model inputs")

# A candidate may change source ownership, but cannot silently drop a
# previously published depth-covered cell during a reviewed policy expansion.
floor = runpy.run_path("tools/check-depth.py")["coverage_floor"]
with tempfile.TemporaryDirectory() as d:
    prior, candidate = Path(d)/"prior.json", Path(d)/"next.json"
    prior.write_text(json.dumps({"tiles":[{"id":"a","depth":{"source":"old"}},{"id":"b"}]}))
    candidate.write_text(json.dumps({"tiles":[{"id":"a","depth":{"source":"new"}},{"id":"b","depth":{"source":"new"}}]}))
    floor(prior,candidate)
    candidate.write_text(json.dumps({"tiles":[{"id":"a"},{"id":"b","depth":{"source":"new"}}]}))
    try:
        floor(prior,candidate)
    except ValueError:
        pass
    else:
        raise AssertionError("Accepted a regression in published depth coverage")

# The 2 m Bassurelle sonar survey lies inside the 20 m Pas-de-Calais model,
# which is listed first and would otherwise claim all of it.
ranked = sorted((s for s in registry if s["region"]=="europe"), key=generate.__globals__["source_priority"])
ranked = [s["dataset"] for s in ranked]
assert max(ranked.index("uk-jncc-bassurelle-"+box) for box in "ab") < ranked.index("fr-shom-pas-de-calais")

# Attribute each block of a shared pack to its source, in source ID order.
sizes = runpy.run_path("tools/depth-sizes.py")["sizes"]
with tempfile.TemporaryDirectory() as d:
    path = Path(d)/"catalog.json"
    raw = b"\x03abc"+b"\xc8\x01"+b"d"*200
    path.write_text(json.dumps({"assets":{"p":{"band":3}},"tiles":[
        {"pack":"p","depth":{"sha256":"a"*64,"sources":{"second":"MSL","first":"LAT"}}},
        {"pack":"p","depth":{"sha256":"a"*64,"sources":{"second":"MSL","first":"LAT"}}},{"pack":"p"}]}))
    pack = path.with_name("a"*64+".depth.pack")
    pack.write_bytes(raw)
    assert sizes(path)=={"first":[0,0,4,0],"second":[0,0,202,0]}
    pack.write_bytes(raw[:-1])
    try:
        sizes(path)
    except ValueError:
        pass
    else:
        raise AssertionError("Accepted a truncated depth pack")

# Report source coverage by physical owner and both logical detail bands.
report = runpy.run_path("tools/depth-report.py")["report"]
fake = {"bands":[{"grid":15},{"grid":5},{"grid":1.25},{"grid":.25},{"grid":.25}],
        "tiles":[{"id":"b4_1512500000_-340000000.osea","features":[2,3],
                  "depth":{"source":"au-sydney-harbour-2004","datum":"EGM2008",
                           "bytes":35,"sha256":"a"*64}}]}
evidence=report(fake,"australia",registry)
assert evidence["depthBytes"]==35 and evidence["uniqueDepthPacks"]==1
assert evidence["logicalBands"]["4"]["tiles"]==evidence["logicalBands"]["5"]["tiles"]==1
assert evidence["logicalBands"]["3"]["tiles"]==0
assert evidence["priorityAreaCells"]["Sydney Harbour"]["4"]==evidence["priorityAreaCells"]["Sydney Harbour"]["5"]

# Everything below builds rasters. Some reader-only hosts lack GDAL.
try:
    from osgeo import gdal, osr
except ImportError:
    print("Skipping raster fixtures: no Python GDAL bindings")
    sys.exit()

# XYZ acquisition must preserve absent cells and the original vertical
# values. The output centers exactly match the selected original samples.
import io, zipfile
xyz = generate.__globals__["xyz_grid"]
with tempfile.TemporaryDirectory() as d:
    root=Path(d)
    src={"dataset":"fixture","horizontalDatum":"EPSG:25832",
         "xyzArchive":{"projectedBounds":[0,0,4,4],"step":2,"members":["a.xyz"]}}
    path=root/"a.zip"
    def make_archive(lines):
        inner=io.BytesIO()
        with zipfile.ZipFile(inner,"w") as z: z.writestr("a.xyz",lines)
        with zipfile.ZipFile(path,"w") as z: z.writestr("a.xyz.zip",inner.getvalue())
    make_archive("0.5 3.5 -5\n1.5 2.5 -9\n2.5 1.5 -10\n")
    ds=gdal.Open(str(xyz(path,src,root)))
    assert ds.GetGeoTransform()==(-.5,2,0,4.5,0,-2)
    assert ds.ReadAsArray()[0,0]==-5 and ds.ReadAsArray()[1,1]==-10
    import math
    assert math.isnan(ds.ReadAsArray()[1,0])
    ds=None
    make_archive("0.6 3.5 -5\n")
    try:
        xyz(path,src,root)
    except ValueError:
        pass
    else:
        raise AssertionError("Invalid XYZ lattice accepted")

# A very large ASCII member is sampled directly from the compressed stream.
# Keep original cells and missing values, and pin the complete member bytes.
ascii_grid = generate.__globals__["esri_ascii_grid"]
with tempfile.TemporaryDirectory() as d:
    root=Path(d)
    raw=(b"ncols 5\nnrows 4\nxllcorner 0\nyllcorner 0\ncellsize 1\n"
         b"NODATA_value -99999\n1 2 3 4 5\n6 7 8 9 10\n"
         b"11 12 13 14 15\n-99999 17 18 19 20\n")
    path=root/"a.zip"
    with zipfile.ZipFile(path,"w",compression=zipfile.ZIP_DEFLATED) as archive:
        archive.writestr("grid.asc",raw)
    src={"dataset":"fixture","horizontalDatum":"EPSG:32752","noData":-99999,
         "rasterSha256":hashlib.sha256(raw).hexdigest(),
         "esriAsciiArchive":{"member":"grid.asc","grid":[0,0,5,4],"step":2}}
    ds=gdal.Open(str(ascii_grid(path,src,root)))
    assert ds.GetGeoTransform()==(-.5,2,0,4.5,0,-2)
    assert ds.ReadAsArray().tolist()==[[1,3,5],[11,13,15]]
    ds=None
    try:
        ascii_grid(path,dict(src,rasterSha256="0"*64),root)
    except ValueError:
        pass
    else:
        raise AssertionError("Changed ESRI-ASCII member accepted")

# Direct public XYZ products are hashed as delivered and rasterized on their
# declared pixel-center lattice. Sparse cells remain missing; no interpolation
# or conversion to conventional sounding points is allowed.
xyz_file = generate.__globals__["xyz_file_grid"]
with tempfile.TemporaryDirectory() as d:
    root=Path(d)
    path=root/"grid.xyz"
    raw=b"0.5 1.5 -5\n0.5 0.5 -9\n1.5 0.5 -10\n"
    path.write_bytes(raw)
    src={"dataset":"fixture","horizontalDatum":"EPSG:32756",
         "hashDomain":"XYZ","sha256":hashlib.sha256(raw).hexdigest(),
         "xyzFile":{"origin":[.5,.5],"size":[2,2],"step":1,
                    "pointCount":3,"negativeOnly":True}}
    validate(path,src)
    ds=gdal.Open(str(xyz_file(path,src,root)))
    assert ds.GetGeoTransform()==(0,1,0,2,0,-1)
    values=ds.ReadAsArray()
    assert values[0,0]==-5 and values[1,0]==-9 and values[1,1]==-10
    assert math.isnan(values[0,1])
    ds=None
    for bad in (b"0.6 1.5 -5\n",b"0.5 1.5 0\n",raw+raw.splitlines(keepends=True)[0]):
        path.write_bytes(bad)
        try:
            xyz_file(path,src,root)
        except ValueError:
            pass
        else:
            raise AssertionError("Invalid direct XYZ lattice accepted")

# The WholeJapan window digest is over the native north-first plane. Both
# the horizontal CRS and node registration are part of its trust boundary.
import numpy as np
validate = generate.__globals__["validate"]
with tempfile.TemporaryDirectory() as d:
    path=Path(d)/"gttm.tif"
    step=1/1800
    pixels=np.array([[5,6],[8,np.nan]],dtype="<f4")
    source={"bounds":[127,26,127+step,26+step],
            "hashDomain":"north-first GtTM float32le",
            "sha256":hashlib.sha256(pixels.tobytes()).hexdigest(),
            "dataset":"gttm-test"}
    def write_grid(shift):
        ds=gdal.GetDriverByName("GTiff").Create(str(path),2,2,1,gdal.GDT_Float32)
        sr=osr.SpatialReference()
        sr.ImportFromEPSG(4612)
        ds.SetSpatialRef(sr)
        ds.SetGeoTransform((127-step/2+shift,step,0,26+step*1.5,0,-step))
        band=ds.GetRasterBand(1)
        band.SetNoDataValue(float("nan"))
        band.WriteArray(pixels)
        band=None
        ds=None
    write_grid(0)
    validate(path,source)
    write_grid(step)
    try:
        validate(path,source)
    except ValueError:
        pass
    else:
        raise AssertionError("WholeJapan node registration not validated")
    # A separate mask could hide reviewed samples without changing the digest.
    write_grid(0)
    with generate.__globals__["gdal_options"](gdal,{"GDAL_TIFF_INTERNAL_MASK":"YES"}):
        ds=gdal.Open(str(path),gdal.GA_Update)
        ds.CreateMaskBand(gdal.GMF_PER_DATASET)
        ds.GetRasterBand(1).GetMaskBand().WriteArray(np.array([[255,0],[255,255]],dtype="u1"))
        ds=None
    try:
        validate(path,source)
    except ValueError:
        pass
    else:
        raise AssertionError("WholeJapan mask not validated")

# Numeric source windows pin grid geometry and the exact negative-only plane.
# An upstream raster change, wrong CRS/lattice, missing coverage or a partial
# footprint response must never create a publishable supplement.
reviewed_numeric = generate.__globals__["reviewed_numeric"]
with tempfile.TemporaryDirectory() as d:
    root=Path(d)
    raw,out=root/"raw.tif",root/"output.tif"
    sr=osr.SpatialReference()
    sr.ImportFromEPSG(4326)
    grid=[130.,.01,0.,-30.,0.,-.01,4,4]
    ds=gdal.GetDriverByName("GTiff").Create(str(raw),4,4,1,gdal.GDT_Float32)
    ds.SetSpatialRef(sr)
    ds.SetGeoTransform(grid[:6])
    data=np.array([[-5.,-8.,1.,-2.],[-4.,np.nan,-3.,-250.],
                   [-100.,-32000.,-12001.,-300.],[-45.,-80.,0.,-1.]],dtype=np.float32)
    ds.GetRasterBand(1).WriteArray(data)
    ds=None
    src={"dataset":"numeric-fixture","bounds":[130,-30.04,130.04,-30],
         "horizontalDatum":"EPSG:4326","noData":-32768,
         "hashDomain":"north-first reviewed underwater float32le",
         "numericGrid":{"sourceGrid":grid,"outputGrid":[130.01,.01,0.,-30.01,0.,-.01,2,2],
                         "sourceWindow":[1,1],"sourceNoData":None}}
    reviewed_numeric(src,out,raw=raw)
    expected=np.array([[-32768,-3],[-32768,-32768]],dtype="<f4")
    src["sha256"]=hashlib.sha256(expected.tobytes()).hexdigest()
    validate(out,src)
    assert np.array_equal(gdal.Open(str(out)).ReadAsArray(),expected)
    for bad in (dict(src,sha256="0"*64),dict(src,horizontalDatum="EPSG:3857")):
        try: validate(out,bad)
        except ValueError: pass
        else: raise AssertionError("Changed numeric grid accepted")
    bad=copy.deepcopy(src)
    bad["numericGrid"]["outputGrid"][0]+=1
    try: reviewed_numeric(bad,out,raw=raw)
    except ValueError: pass
    else: raise AssertionError("Misaligned numeric window accepted")
    # WFS source selection: only the eligible, original surveyed footprint
    # may claim sample cells, not the bounding rectangle or interpolated DEM.
    masksrc=copy.deepcopy(src)
    masksrc["numericGrid"]["footprint"]={"zone":"shallow","maximumInputResolution":30}
    footprint=root/"index.json"
    features=[{"type":"Feature","properties":{"depthZ":"shallow","dType":"sampled","resolution":10,"filename":"survey"},
               "geometry":{"type":"Polygon","coordinates":[[[130,-30],[130.04,-30],[130.04,-30.04],[130,-30.04],[130,-30]]]}}]
    collection={"type":"FeatureCollection","numberMatched":1,"numberReturned":1,
                "crs":{"properties":{"name":"urn:ogc:def:crs:EPSG::4326"}},"features":features}
    footprint.write_text(json.dumps(collection))
    eligibility=generate.__globals__["survey_footprint"](masksrc,footprint,grid)
    assert eligibility.sum()==4 and eligibility[1:3,1:3].all()
    for field,value in (("numberMatched",2),("numberReturned",0)):
        footprint.write_text(json.dumps(dict(collection,**{field:value})))
        try: generate.__globals__["survey_footprint"](masksrc,footprint,grid)
        except ValueError: pass
        else: raise AssertionError("Incomplete IMAS source index accepted")
    collection["features"][0]["properties"]["dType"]="DEM"
    footprint.write_text(json.dumps(collection))
    try: generate.__globals__["survey_footprint"](masksrc,footprint,grid)
    except ValueError: pass
    else: raise AssertionError("Resampled DEM fill accepted as sampled IMAS source")
