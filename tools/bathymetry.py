"""Acquire only pinned inputs. The NetCDF history includes a server timestamp,
so hash the elevation plane in north-first little-endian order after checking
its spatial reference, sign, units and grid alignment.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import subprocess
import zipfile

ROOT = Path(__file__).resolve().parents[1]
REGISTRY = ROOT / "config/bathymetry.json"


def validate(path, record):
    if record["hashDomain"] in ("zip","GMT classic NetCDF"):
        with path.open("rb") as f:
            digest = hashlib.file_digest(f, "sha256").hexdigest()
    else:
        from osgeo import gdal
        gdal.UseExceptions()
        ds = gdal.Open(str(path))
        x, y, east, north = record["bounds"]
        width, height = ds.RasterXSize, ds.RasterYSize
        band = ds.GetRasterBand(1)
        expected = (x, 1/240, 0, north+1/240, 0, -1/240)
        if (width != (east-x)*240+1 or height != (north-y)*240+1 or
                ds.RasterCount != 1 or band.DataType != gdal.GDT_Int16 or
                ds.GetMetadataItem("crs#epsg_code") != "EPSG:4326" or
                band.GetMetadataItem("standard_name") != "height_above_mean_sea_level" or
                band.GetUnitType() != "m" or band.GetNoDataValue() != -32767 or
                any(abs(a-b)>1e-8 for a,b in zip(ds.GetGeoTransform(),expected))):
            raise ValueError("Unexpected elevation grid")
        h = hashlib.sha256()
        for start in range(0, height, 64):
            h.update(band.ReadAsArray(0,start,width,min(64,height-start)).astype("<i2").tobytes())
        digest = h.hexdigest()
    if digest != record["sha256"]:
        raise ValueError(f"Unreviewed edition of {record['dataset']} ({digest})")


def gmt_grid(path, source):
    # These pinned GMT classic files store one north-first, node-registered
    # big-endian vector. GDAL otherwise sees one enormous scanline.
    from xml.sax.saxutils import escape
    w,s,e,n = source["bounds"]
    width,height = round((e-w)*1800)+1,round((n-s)*1800)+1
    offset=path.stat().st_size-width*height*4
    if offset!=1392:
        raise ValueError("Unexpected GMT layout")
    vrt = path.with_suffix(".vrt")
    step = 1/1800
    vrt.write_text(f"""<VRTDataset rasterXSize="{width}" rasterYSize="{height}">
<SRS>EPSG:4612</SRS>
<GeoTransform>{w-step/2},{step},0,{n+step/2},0,{-step}</GeoTransform>
<VRTRasterBand dataType="Float32" band="1" subClass="VRTRawRasterBand">
<SourceFilename relativeToVRT="1">{escape(path.name)}</SourceFilename>
<ImageOffset>{offset}</ImageOffset><PixelOffset>4</PixelOffset>
<LineOffset>{4*width}</LineOffset><ByteOrder>MSB</ByteOrder>
<NoDataValue>nan</NoDataValue></VRTRasterBand></VRTDataset>""")
    return vrt


def acquire(cache, source, refresh):
    path = cache / source["dataset"]
    raster = path.with_suffix(".tif")
    if not refresh and "member" in source and raster.exists():
        with raster.open("rb") as f:
            if hashlib.file_digest(f,"sha256").hexdigest()==source["rasterSha256"]:
                return raster
        raise ValueError("Corrupt cached GeoTIFF")
    if refresh or not path.exists():
        tmp = path.with_suffix(".incoming")
        print(f"Fetching {source['dataset']}", flush=True)
        # Use the same HTTPS, bounded retry and low-speed controls as the
        # geography inputs. Validate the canonical plane for dynamic NetCDF.
        subprocess.run(["bash", str(ROOT/"tools/sources.sh"), "depth",
                        source["url"], str(tmp)], check=True)
        validate(tmp,source)
        tmp.replace(path)
    else:
        validate(path,source)
    if source["hashDomain"]=="GMT classic NetCDF":
        return gmt_grid(path,source)
    if "member" in source:
        import shutil
        with zipfile.ZipFile(path) as z, z.open(source["member"]) as stream, raster.with_suffix(".partial").open("wb") as out:
            shutil.copyfileobj(stream,out)
        with raster.with_suffix(".partial").open("rb") as f:
            if hashlib.file_digest(f,"sha256").hexdigest()!=source["rasterSha256"]:
                raise ValueError("Unexpected GeoTIFF member")
        raster.with_suffix(".partial").replace(raster)
        path.unlink()
        return raster
    return path


def acquire_sources(cache, sources, refresh):
    # GMT files are independent single streams. Keep archive extraction
    # and GDAL plane validation sequential to bound scratch space and RAM.
    ids = [s["dataset"] for s in sources]
    if len(ids) != len(set(ids)):
        raise ValueError("Duplicate depth source")
    with ThreadPoolExecutor(max_workers=3) as pool:
        pending = {s["dataset"]: pool.submit(acquire, cache, s, refresh)
                   for s in sources if s["hashDomain"] == "GMT classic NetCDF"}
        for source in sources:
            key = source["dataset"]
            path = pending[key].result() if key in pending else acquire(cache, source, refresh)
            print(f"Verified {key}", flush=True)
            yield source, path


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("market",choices=("australia","japan"))
    parser.add_argument("catalog",type=Path)
    parser.add_argument("--cache",type=Path,default=Path("cache/depth"))
    parser.add_argument("--exe",default="./osea-bathymetry")
    parser.add_argument("--refresh",action="store_true")
    args = parser.parse_args()
    args.cache.mkdir(parents=True,exist_ok=True)
    enabled = lambda key: os.environ.get("OSEA_ENABLE_"+key,"ON")=="ON"
    options = {name:enabled("DEPTH_"+name.upper()) for name in ("contours","areas")}
    if not enabled("BATHYMETRY") or not any(options.values()):
        return
    spec = []
    sources = [s for s in json.loads(REGISTRY.read_text())
               if s["region"] == args.market and s["redistribution"] == "approved"
               and enabled(s["switch"])]
    for source, path in acquire_sources(args.cache, sources, args.refresh):
        processing = json.dumps([source,options],sort_keys=True).encode()
        source["processingSha256"]=hashlib.sha256(processing+b"".join(
            (ROOT/name).read_bytes() for name in ("generator/bathymetry.cpp",
            "generator/hydro_attach.hpp","generator/hydro_raster.hpp","generator/hydro_topology.hpp","include/osea/hydro.hpp","tools/bathymetry.py"))).hexdigest()
        spec.append({"path":str(path),"metadata":source})
    if spec:
        subprocess.run([args.exe,str(args.catalog)],input=json.dumps(dict(options,sources=spec,cache=str(args.cache/"blocks"),refresh=args.refresh)),
                       text=True,check=True)


if __name__ == "__main__":
    main()
