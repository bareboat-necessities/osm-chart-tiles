# Copyright (c) 2026 Mikhail Grushinskiy
"""Acquire only pinned inputs. The NetCDF history includes a server timestamp,
so hash the elevation plane in north-first little-endian order after checking
its spatial reference, sign, units and grid alignment.
"""
import argparse
from contextlib import ExitStack, contextmanager
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import math
import os
from pathlib import Path
import subprocess
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
REGISTRY = ROOT / "config/bathymetry.json"


@contextmanager
def gdal_options(gdal, options):
    """Use the GDAL 3.8 Python API shipped by Ubuntu 24.04."""
    previous = {key: gdal.GetConfigOption(key) for key in options}
    try:
        for key, value in options.items():
            gdal.SetConfigOption(key, value)
        yield
    finally:
        for key, value in previous.items():
            gdal.SetConfigOption(key, value)


def validate(path, record):
    if record["hashDomain"] == "north-first filtered CSIRO float32le":
        from osgeo import gdal, osr
        gdal.UseExceptions()
        ds = gdal.Open(str(path))
        band = ds.GetRasterBand(1) if ds else None
        reference = osr.SpatialReference()
        reference.ImportFromEPSG(9473)
        left, top, width, height = record["csiroEstuaryWindow"]["projectedWindow"]
        nodata = band.GetNoDataValue() if band else None
        if (not ds or ds.RasterCount != 1 or
                (ds.RasterXSize, ds.RasterYSize) != (width, height) or
                ds.GetGeoTransform() != (left,5,0,top,0,-5) or
                not ds.GetSpatialRef() or not ds.GetSpatialRef().IsSame(reference) or
                band.DataType != gdal.GDT_Float32 or nodata is None or
                not math.isnan(nodata) or band.GetMaskFlags() != gdal.GMF_NODATA):
            raise ValueError("Unexpected filtered CSIRO estuary window")
        h = hashlib.sha256()
        for start in range(0, height, 256):
            h.update(band.ReadAsArray(0,start,width,min(256,height-start)).astype("<f4").tobytes())
        if h.hexdigest() != record["rasterSha256"]:
            raise ValueError("Unexpected filtered CSIRO estuary samples")
        return
    if record["hashDomain"] in ("zip","7z","GMT classic NetCDF","GeoTIFF","NetCDF","XYZ"):
        with path.open("rb") as f:
            digest = hashlib.file_digest(f, "sha256").hexdigest()
    else:
        from osgeo import gdal
        gdal.UseExceptions()
        ds = gdal.Open(str(path))
        x, y, east, north = record["bounds"]
        width, height = ds.RasterXSize, ds.RasterYSize
        band = ds.GetRasterBand(1)
        lat = record["hashDomain"] == "north-first LAT float32le"
        if record["hashDomain"] == "north-first elevation float32le":
            from osgeo import osr
            left, top, cols, rows = record["projectedWindow"]
            reference = osr.SpatialReference()
            reference.SetFromUserInput(record["horizontalDatum"])
            # The sample hash does not cover an independent validity mask.
            # Only the reviewed NoData value may suppress projected pixels.
            if (band.GetMaskFlags() != gdal.GMF_NODATA or
                    not ds.GetSpatialRef() or not ds.GetSpatialRef().IsSame(reference) or
                    ds.GetGeoTransform() != (left,1,0,top,0,-1) or
                    (width,height) != (cols,rows) or ds.RasterCount != 1 or
                    band.DataType != gdal.GDT_Float32 or band.GetNoDataValue() != record["noData"]):
                raise ValueError("Unexpected projected elevation window")
        elif record["hashDomain"] == "north-first geographic elevation float32le":
            # Numeric image service exports are not map screenshots. Pin
            # the returned lattice and sample plane, not volatile TIFF tags.
            from osgeo import osr
            expected = record["geographicGrid"]
            sr = osr.SpatialReference()
            sr.ImportFromEPSG(4326)
            sr.SetAxisMappingStrategy(osr.OAMS_TRADITIONAL_GIS_ORDER)
            actual = ds.GetSpatialRef()
            if actual:
                actual.SetAxisMappingStrategy(osr.OAMS_TRADITIONAL_GIS_ORDER)
            if (ds.RasterCount != 1 or band.DataType != gdal.GDT_Float32 or
                    (width,height) != tuple(expected[6:]) or
                    not actual or not actual.IsSame(sr) or
                    band.GetNoDataValue() is not None or
                    band.GetMaskFlags() != gdal.GMF_ALL_VALID or
                    record["noData"] != 0 or
                    any(abs(a-b)>1e-10 for a,b in zip(ds.GetGeoTransform(),expected[:6]))):
                raise ValueError("Unexpected numeric geographic elevation export")
        elif lat:
            expected = (x, 1/960, 0, north, 0, -1/960)
            nodata = band.GetNoDataValue()
            if (width != round((east-x)*960) or height != round((north-y)*960) or
                    ds.RasterCount != 1 or band.DataType != gdal.GDT_Float32 or
                    ds.GetMetadataItem("NC_GLOBAL#grid_mapping_epsg_code") != "EPSG:4326" or
                    band.GetMetadataItem("long_name") != "Elevation relative to Lowest Astronomical Tide datum" or
                    band.GetUnitType() != "m" or
                    record["noData"] != "NaN" or nodata is None or not math.isnan(nodata) or
                    any(abs(a-b)>1e-8 for a,b in zip(ds.GetGeoTransform(),expected))):
                raise ValueError("Unexpected EMODnet grid, vertical reference or missing-data marker")
        elif record["hashDomain"] == "north-first reviewed underwater float32le":
            expected = record["numericGrid"]["outputGrid"]
            check_numeric_grid(ds, record["horizontalDatum"], expected, record["noData"])
            import numpy as np
            for start in range(0, height, 64):
                a = band.ReadAsArray(0,start,width,min(64,height-start))
                good = a != record["noData"]
                if np.any(good & (~np.isfinite(a) | (a >= 0) | (a < -12000))):
                    raise ValueError("Unexpected reviewed underwater elevation")
        elif record["hashDomain"] == "north-first GtTM float32le":
            from osgeo import osr
            step=1/1800
            expected=(x-step/2,step,0,north+step/2,0,-step)
            sr=osr.SpatialReference()
            sr.ImportFromEPSG(4612)
            sr.SetAxisMappingStrategy(osr.OAMS_TRADITIONAL_GIS_ORDER)
            nodata=band.GetNoDataValue()
            if (width != round((east-x)*1800)+1 or height != round((north-y)*1800)+1 or
                    ds.RasterCount != 1 or band.DataType != gdal.GDT_Float32 or
                    not ds.GetSpatialRef() or not ds.GetSpatialRef().IsSame(sr) or
                    nodata is None or not math.isnan(nodata) or
                    band.GetMaskFlags() != gdal.GMF_NODATA or
                    any(abs(a-b)>1e-8 for a,b in zip(ds.GetGeoTransform(),expected))):
                raise ValueError("Unexpected native WholeJapan grid")
        elif record["hashDomain"] == "north-first elevation int16le":
            expected = (x, 1/240, 0, north+1/240, 0, -1/240)
            if (width != (east-x)*240+1 or height != (north-y)*240+1 or
                ds.RasterCount != 1 or band.DataType != gdal.GDT_Int16 or
                ds.GetMetadataItem("crs#epsg_code") != "EPSG:4326" or
                band.GetMetadataItem("standard_name") != "height_above_mean_sea_level" or
                band.GetUnitType() != "m" or band.GetNoDataValue() != -32767 or
                any(abs(a-b)>1e-8 for a,b in zip(ds.GetGeoTransform(),expected))):
                raise ValueError("Unexpected elevation grid")
        else:
            raise ValueError("Unknown source hash domain")
        h = hashlib.sha256()
        for start in range(0, height, 64):
            h.update(band.ReadAsArray(0,start,width,min(64,height-start)).astype("<f4" if band.DataType == gdal.GDT_Float32 else "<i2").tobytes())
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


def reviewed_slice(path, source, work):
    """Select a pinned CF time slice and keep only explicitly reviewed QC flags."""
    from osgeo import gdal, osr
    import numpy as np
    gdal.UseExceptions()
    spec = source["netcdfSlice"]
    def open_var(name):
        return gdal.Open(f'NETCDF:"{path.resolve()}":{name}')
    alt, qc = open_var(spec["value"]), open_var(spec["quality"])
    gt = alt.GetGeoTransform()
    width, height = spec["width"], spec["height"]
    band = spec["band"]
    w, south, east, north = source["bounds"]
    expected = (w, (east-w)/width, 0, north, 0, (south-north)/height)
    if (alt.RasterCount != band or qc.RasterCount != band or
            (alt.RasterXSize,alt.RasterYSize)!=(width,height) or
            (qc.RasterXSize,qc.RasterYSize)!=(width,height) or
            any(abs(a-b)>1e-8 for a,b in zip(gt,expected)) or
            qc.GetGeoTransform()!=gt or
            alt.GetMetadataItem("latitude#horizontal_datum_name")!="WGS84 (EPSG:4326)" or
            alt.GetMetadataItem("longitude#horizontal_datum_name")!="WGS84 (EPSG:4326)" or
            alt.GetMetadataItem("NC_GLOBAL#geospatial_vertical_positive")!="up" or
            alt.GetMetadataItem("ALT#units")!="meters" or
            qc.GetMetadataItem("ALT_QC#flag_values")!="{0,1,2,3,4,5,6,7,8,9}"):
        raise ValueError("Unexpected reviewed NetCDF grid")
    a, q = alt.GetRasterBand(band), qc.GetRasterBand(band)
    if (a.GetMetadataItem("NETCDF_DIM_time")!=spec["time"] or
            q.GetMetadataItem("NETCDF_DIM_time")!=spec["time"] or
            a.GetNoDataValue()!=source["noData"]):
        raise ValueError("Unexpected reviewed survey slice")
    values = a.ReadAsArray()
    values = np.where(np.isfinite(values) & (values < 0) &
                      np.isin(q.ReadAsArray(),spec["allowed"]),values,source["noData"])
    if not np.any(values != source["noData"]):
        raise ValueError("Empty reviewed survey")
    out=work/(source["dataset"]+".tif")
    ds=gdal.GetDriverByName("GTiff").Create(str(out),width,height,1,gdal.GDT_Float32)
    sr=osr.SpatialReference()
    sr.ImportFromEPSG(4326)
    ds.SetSpatialRef(sr)
    ds.SetGeoTransform(gt)
    rb=ds.GetRasterBand(1)
    rb.SetNoDataValue(source["noData"])
    rb.WriteArray(values)
    rb=None
    ds=None
    return out


def fetch_window(source, path):
    """Fetch only reviewed native pixels, without a second resampling step."""
    from osgeo import gdal
    gdal.UseExceptions()
    left, top, cols, rows = source["projectedWindow"]
    if not source["url"].startswith("https://") or min(cols, rows) <= 0 or cols*rows > 25000000:
        raise ValueError("Invalid raster window")
    with gdal_options(gdal, {"GDAL_DISABLE_READDIR_ON_OPEN":"EMPTY_DIR",
                              "GDAL_HTTP_MULTIRANGE":"SERIAL",
                              "GDAL_HTTP_MAX_RETRY":"2","GDAL_HTTP_TIMEOUT":"90"}):
        ds = gdal.Translate(str(path), "/vsicurl/" + source["url"],
                            format="GTiff", projWin=[left,top,left+cols,top-rows],
                            options=["-epo"], creationOptions=["TILED=YES","COMPRESS=DEFLATE"])
        ds.FlushCache()
        ds = None


def whole_japan_window(source, path):
    """Pin a bounded native grid window instead of downloading the 5.7GB HDF5."""
    from osgeo import gdal, osr
    import numpy as np
    gdal.UseExceptions()
    if source["url"] != "https://kiyuu.bosai.go.jp/GtTM/WholeJapan2020.grd":
        raise ValueError("Unexpected WholeJapan input URL")
    w,s,e,n=source["bounds"]
    if not (117<=w<e<=155 and 20<=s<n<=49):
        raise ValueError("Invalid WholeJapan window")
    coords=[(v-origin)*1800 for v,origin in zip((w,s,e,n),(117,20,117,20))]
    if any(abs(c-round(c))>1e-7 for c in coords):
        raise ValueError("Window not aligned with source nodes")
    x0,y0,x1,y1=map(round,coords)
    width,height=x1-x0+1,y1-y0+1
    if width*height>25000000:
        raise ValueError("WholeJapan sample limit exceeded")
    def open_var(name):
        return gdal.Open('HDF5:"/vsicurl/'+source["url"]+'"://'+name)
    with gdal_options(gdal, {"GDAL_DISABLE_READDIR_ON_OPEN":"EMPTY_DIR",
                              "GDAL_HTTP_TIMEOUT":"90","GDAL_HTTP_MAX_RETRY":"2"}):
        x,y=open_var("x").ReadAsArray()[0],open_var("y").ReadAsArray()[0]
        if (x.shape!=(68401,) or y.shape!=(52201,) or
                not np.allclose(x,117+np.arange(68401)/1800,rtol=0,atol=1e-8) or
                not np.allclose(y,20+np.arange(52201)/1800,rtol=0,atol=1e-8)):
            raise ValueError("WholeJapan axes changed")
        z=open_var("z")
        if ((z.RasterXSize,z.RasterYSize)!=(68401,52201) or z.RasterCount!=1 or
                z.GetRasterBand(1).DataType!=gdal.GDT_Float32 or
                not math.isnan(z.GetRasterBand(1).GetNoDataValue())):
            raise ValueError("WholeJapan elevation layout changed")
        values=z.ReadAsArray(x0,y0,width,height)[::-1]
    ds=gdal.GetDriverByName("GTiff").Create(str(path),width,height,1,gdal.GDT_Float32,
                                            options=["TILED=YES","COMPRESS=DEFLATE"])
    sr=osr.SpatialReference()
    sr.ImportFromEPSG(4612)
    ds.SetSpatialRef(sr)
    step=1/1800
    ds.SetGeoTransform((w-step/2,step,0,n+step/2,0,-step))
    rb=ds.GetRasterBand(1)
    rb.SetNoDataValue(float("nan"))
    rb.WriteArray(values)
    rb=None
    ds=None


def check_numeric_grid(ds, crs, grid, nodata):
    """Check exact source/output lattice, band type, CRS and mask semantics."""
    from osgeo import gdal, osr
    ref = osr.SpatialReference()
    ref.SetFromUserInput(crs)
    ref.SetAxisMappingStrategy(osr.OAMS_TRADITIONAL_GIS_ORDER)
    actual = ds.GetSpatialRef()
    if actual:
        actual.SetAxisMappingStrategy(osr.OAMS_TRADITIONAL_GIS_ORDER)
    rb = ds.GetRasterBand(1)
    nd = rb.GetNoDataValue()
    if nodata == "NaN":
        nd_ok = nd is not None and math.isnan(nd)
    elif nodata is None:
        nd_ok = nd is None
    else:
        nd_ok = nd is not None and math.isclose(nd,nodata,rel_tol=1e-7,abs_tol=1e-10)
    if (ds.RasterCount != 1 or not actual or not actual.IsSame(ref) or
            (ds.RasterXSize,ds.RasterYSize) != tuple(grid[6:]) or
            rb.DataType != gdal.GDT_Float32 or not nd_ok or
            rb.GetMaskFlags() != (gdal.GMF_ALL_VALID if nodata is None else gdal.GMF_NODATA) or
            any(abs(a-b)>1e-7 for a,b in zip(ds.GetGeoTransform(),grid[:6]))):
        raise ValueError("Unexpected reviewed numeric raster lattice or mask")


def survey_footprint(source, footprint_path, grid):
    """Rasterize only the eligible polygons in IMAS's original source index.

    The 10 m composite contains coarser DEM fill. Its high-resolution raster
    spacing alone is not evidence of high-resolution source observations.
    """
    from osgeo import gdal, ogr, osr
    import numpy as np
    data = json.loads(footprint_path.read_text())
    features = data["features"]
    spec = source["numericGrid"]["footprint"]
    if (data["type"] != "FeatureCollection" or not features or
            data.get("numberMatched") != len(features) or data.get("numberReturned") != len(features) or
            data.get("crs",{}).get("properties",{}).get("name") not in
                ("urn:ogc:def:crs:EPSG::4326", "EPSG:4326")):
        raise ValueError("Incomplete or unexpected IMAS footprint response")
    geographic, projected = osr.SpatialReference(), osr.SpatialReference()
    geographic.ImportFromEPSG(4326)
    projected.SetFromUserInput(source["horizontalDatum"])
    for ref in (geographic,projected):
        ref.SetAxisMappingStrategy(osr.OAMS_TRADITIONAL_GIS_ORDER)
    tx = osr.CoordinateTransformation(geographic,projected)
    vector = ogr.GetDriverByName("Memory").CreateDataSource("")
    layer = vector.CreateLayer("eligible",projected,ogr.wkbPolygon)
    def polygons(g):
        if g.GetGeometryName() == "POLYGON":
            yield g.Clone()
        elif g.GetGeometryName() in ("GEOMETRYCOLLECTION","MULTIPOLYGON"):
            for child in g:
                yield from polygons(child)
    for f in features:
        p = f["properties"]
        if (p["depthZ"] != spec["zone"] or p["dType"] != "sampled" or
                not 0 < p["resolution"] <= spec["maximumInputResolution"] or
                not isinstance(p["filename"],str)):
            raise ValueError("Unexpected IMAS source-index classification")
        for polygon in polygons(ogr.CreateGeometryFromJson(json.dumps(f["geometry"]))):
            if polygon.Transform(tx) != 0:
                raise ValueError("Cannot project IMAS footprint")
            if not polygon.IsValid():
                polygon = polygon.MakeValid()
            for part in polygons(polygon):
                feature = ogr.Feature(layer.GetLayerDefn())
                feature.SetGeometry(part)
                if layer.CreateFeature(feature) != 0:
                    raise ValueError("Cannot record eligible IMAS source polygon")
    width,height = grid[6:]
    mask = gdal.GetDriverByName("MEM").Create("",width,height,1,gdal.GDT_Byte)
    mask.SetSpatialRef(projected)
    mask.SetGeoTransform(grid[:6])
    mask.GetRasterBand(1).Fill(0)
    if not layer.GetFeatureCount() or gdal.RasterizeLayer(mask,[1],layer,burn_values=[1]) != 0:
        raise ValueError("Empty IMAS survey footprint")
    a = mask.ReadAsArray().astype(bool)
    # The service rounds geographic coordinates. Keep the interior only,
    # conservatively discarding a one-pixel rim of the polygon coverage.
    inside = np.zeros(a.shape,dtype=bool)
    inside[1:-1,1:-1] = (a[1:-1,1:-1] & a[:-2,1:-1] & a[2:,1:-1] &
                        a[1:-1,:-2] & a[1:-1,2:])
    return inside


def reviewed_numeric(source, output, raw=None, footprint_path=None):
    """Fetch a bounded native raster window or a numeric service GeoTIFF.

    Pin the canonical negative-only sample plane after applying the published
    validity footprint. Never infer depth from a rendered map, interpolate
    missing samples or use the entire mainland COG as a release artifact.
    """
    from osgeo import gdal
    import numpy as np
    gdal.UseExceptions()
    spec = source["numericGrid"]
    expected = spec["sourceGrid"]
    grid = spec["outputGrid"]
    width,height = grid[6:]
    if min(width,height) <= 0 or width*height > 25000000:
        raise ValueError("Invalid bounded numeric window")
    with tempfile.TemporaryDirectory() as d:
        tmp = Path(d)
        if raw is None:
            if "sourceWindow" in spec:
                raw = "/vsicurl/" + source["url"]
            else:
                raw = tmp/"download.tif"
                subprocess.run(["bash",str(ROOT/"tools/sources.sh"),"depth",source["url"],str(raw)],check=True)
        with gdal_options(gdal,{"GDAL_DISABLE_READDIR_ON_OPEN":"EMPTY_DIR","GDAL_HTTP_MULTIRANGE":"SERIAL",
                                "GDAL_HTTP_MAX_RETRY":"2","GDAL_HTTP_TIMEOUT":"90"}):
            ds = gdal.Open(str(raw))
            check_numeric_grid(ds,source["horizontalDatum"],expected,spec["sourceNoData"])
            x,y = spec.get("sourceWindow",[0,0])
            gt = ds.GetGeoTransform()
            left,top = gdal.ApplyGeoTransform(gt,x,y)
            if (min(x,y)<0 or x+width>ds.RasterXSize or y+height>ds.RasterYSize or
                    any(abs(a-b)>1e-7 for a,b in zip(grid[:6],(left,gt[1],gt[2],top,gt[4],gt[5])))):
                raise ValueError("Numeric window does not match source lattice")
            a = ds.GetRasterBand(1).ReadAsArray(x,y,width,height)
            ref = ds.GetSpatialRef().Clone()
            ds=None
        good = np.isfinite(a) & (a < 0) & (a >= -12000)
        if "minimumDepth" in spec:
            good &= a <= -spec["minimumDepth"]
        if isinstance(spec["sourceNoData"],(int,float)):
            good &= a != np.float32(spec["sourceNoData"])
        if "footprint" in spec:
            if footprint_path is None:
                footprint_path = tmp/"footprint.json"
                subprocess.run(["bash",str(ROOT/"tools/sources.sh"),"depth",spec["footprint"]["url"],str(footprint_path)],check=True)
            good &= survey_footprint(source,footprint_path,grid)
        if not np.any(good):
            raise ValueError("No reviewed underwater pixels")
        result = np.where(good,a,source["noData"]).astype("<f4")
        ds=gdal.GetDriverByName("GTiff").Create(str(output),width,height,1,gdal.GDT_Float32,
            options=["TILED=YES","COMPRESS=DEFLATE"])
        ds.SetSpatialRef(ref)
        ds.SetGeoTransform(grid[:6])
        rb=ds.GetRasterBand(1)
        rb.SetNoDataValue(source["noData"])
        rb.WriteArray(result)
        rb=None
        ds=None


def csiro_estuary_window(source, path):
    """Fetch one bounded CSIRO COG window and retain reviewed mask classes."""
    import numpy as np
    from osgeo import gdal, osr
    gdal.UseExceptions()
    spec = source["csiroEstuaryWindow"]
    base = "https://data.csiro.au/dap/ws/v2/collections/72113"
    def metadata(url):
        raw = subprocess.check_output(["curl","--fail","--silent","--show-error",
            "--location","--max-time","90","--retry","5","--retry-delay","2",
            "--retry-all-errors",url])
        return json.loads(raw)
    collection = metadata(base)
    if (collection.get("dataCollectionId") != 72113 or
            collection.get("versionNumber") != 1 or
            collection.get("dataVersionNumber") != 1 or
            collection.get("collectionSize") != 15523812740 or
            collection.get("fileCount") != 2 or
            collection.get("accessLevel") != "Public" or
            collection.get("licence") != "Creative Commons Attribution 4.0 International Licence"):
        raise ValueError("Unexpected CSIRO collection edition or rights")
    listing = metadata(base+"/data")
    if listing.get("licence") != collection["licence"]:
        raise ValueError("Unexpected CSIRO data license")
    files = {row["id"]:row for row in listing["file"]}
    expected = {
      87502071:("CSIRO_COS_GBRF_TOPOBATHY_V8_5m_DEM.tif",15399086899,gdal.GDT_Float32,float("nan")),
      87502070:("CSIRO_COS_GBRF_TOPOBATHY_V8_5m_FLAGS.tif",124725841,gdal.GDT_Byte,255),
    }
    datasets = []
    options = {"GDAL_DISABLE_READDIR_ON_OPEN":"EMPTY_DIR","GDAL_HTTP_MULTIRANGE":"YES",
               "GDAL_HTTP_MAX_RETRY":"5","GDAL_HTTP_RETRY_DELAY":"2",
               "GDAL_HTTP_LOW_SPEED_LIMIT":"1024","GDAL_HTTP_LOW_SPEED_TIME":"120"}
    with gdal_options(gdal,options):
        for file_id,(name,size,data_type,nodata) in expected.items():
            row = files.get(file_id)
            if (not row or row.get("filename") != name or row.get("fileSize") != size or
                    row.get("link",{}).get("href") != base+"/data/"+str(file_id)):
                raise ValueError("Unexpected CSIRO source file")
            ds = gdal.Open("/vsicurl/"+row["link"]["href"])
            band = ds.GetRasterBand(1) if ds else None
            actual_nodata = band.GetNoDataValue() if band else None
            reference = osr.SpatialReference()
            reference.ImportFromEPSG(9473)
            if (not ds or ds.GetDriver().ShortName != "GTiff" or ds.RasterCount != 1 or
                    (ds.RasterXSize,ds.RasterYSize) != (308000,449000) or
                    ds.GetGeoTransform() != (595000,5,0,-1000000,0,-5) or
                    not ds.GetSpatialRef() or not ds.GetSpatialRef().IsSame(reference) or
                    band.DataType != data_type or actual_nodata is None or
                    (math.isnan(nodata) and not math.isnan(actual_nodata)) or
                    (not math.isnan(nodata) and actual_nodata != nodata)):
                raise ValueError("Unexpected CSIRO COG layout")
            datasets.append(ds)
        left,top,width,height = spec["projectedWindow"]
        xoff = (left-595000)//5
        yoff = (-1000000-top)//5
        if (left%5 or top%5 or min(xoff,yoff,width,height)<=0 or
                xoff+width>308000 or yoff+height>449000 or width*height>120000000):
            raise ValueError("Invalid CSIRO estuary window")
        out = gdal.GetDriverByName("GTiff").Create(str(path),width,height,1,gdal.GDT_Float32,
            options=["TILED=YES","COMPRESS=DEFLATE","PREDICTOR=3","BIGTIFF=IF_SAFER"])
        reference = osr.SpatialReference()
        reference.ImportFromEPSG(9473)
        out.SetSpatialRef(reference)
        out.SetGeoTransform((left,5,0,top,0,-5))
        output = out.GetRasterBand(1)
        output.SetNoDataValue(float("nan"))
        source_hash = hashlib.sha256()
        raster_hash = hashlib.sha256()
        counts = [0]*8
        negative = [0]*8
        allowed = np.asarray(spec["allowedFlags"],dtype=np.uint8)
        if list(allowed) != [1,2,3,4,5]:
            raise ValueError("Unreviewed CSIRO source classes")
        for start in range(0,height,256):
            rows = min(256,height-start)
            elevation = datasets[0].GetRasterBand(1).ReadAsArray(
                xoff,yoff+start,width,rows).astype("<f4",copy=False)
            flags = datasets[1].GetRasterBand(1).ReadAsArray(
                xoff,yoff+start,width,rows).astype("u1",copy=False)
            source_hash.update(elevation.tobytes())
            source_hash.update(flags.tobytes())
            below = np.isfinite(elevation) & (elevation < 0)
            for value in range(8):
                selected = flags == value
                counts[value] += int(selected.sum())
                negative[value] += int((below & selected).sum())
            keep = below & np.isin(flags,allowed)
            filtered = np.where(keep,elevation,np.nan).astype("<f4")
            raster_hash.update(filtered.tobytes())
            output.WriteArray(filtered,0,start)
        output = None
        out = None
    datasets.clear()
    if (source_hash.hexdigest() != source["sha256"] or
            raster_hash.hexdigest() != source["rasterSha256"] or
            counts != spec["flagCounts"] or negative != spec["negativeFlagCounts"]):
        path.unlink(missing_ok=True)
        raise ValueError("Unexpected CSIRO estuary samples or source mask")


def acquire(cache, source, refresh, archives=None):
    # Some providers replace the raster at a stable URL. A restored cache
    # can contain earlier editions. Never select one by dataset name alone.
    if source.get("rollingUrl"):
        cache = cache / source["sha256"]
        cache.mkdir(exist_ok=True)
    path = cache / source["dataset"]
    raster = path.with_suffix(".bag" if source.get("bagMember") else ".nc" if source.get("hrNetcdf") else ".tif")
    if not refresh and "member" in source and raster.exists():
        with raster.open("rb") as f:
            if hashlib.file_digest(f,"sha256").hexdigest()==source["rasterSha256"]:
                return raster
        raise ValueError("Corrupt cached GeoTIFF")
    # Several reviewed rasters may share one archive. Only reuse a file
    # verified during this locked acquisition, including on forced refresh.
    shared = archives is not None and "member" in source
    if shared and source["sha256"] in archives:
        path = archives[source["sha256"]]
    elif refresh or not path.exists():
        tmp = path.with_suffix(".incoming")
        print(f"Fetching {source['dataset']}", flush=True)
        # Use the same HTTPS, bounded retry and low-speed controls as the
        # geography inputs. Validate the canonical plane for dynamic NetCDF.
        if "projectedWindow" in source:
            fetch_window(source, tmp)
        elif source.get("wholeJapanWindow"):
            whole_japan_window(source,tmp)
        elif "numericGrid" in source:
            reviewed_numeric(source,tmp)
        elif source.get("csiroEstuaryWindow"):
            csiro_estuary_window(source,tmp)
        else:
            subprocess.run(["bash", str(ROOT/"tools/sources.sh"), "depth",
                            source["url"], str(tmp)], check=True)
        validate(tmp,source)
        tmp.replace(path)
        if "projectedWindow" in source:
            # Sidecars are resolved by filename. Reopen the actual cache key.
            validate(path,source)
    else:
        validate(path,source)
    if source["hashDomain"] == "north-first LAT float32le":
        # The ERDDAP subset reports EPSG:4326 as a global attribute only.
        from osgeo import gdal
        vrt = path.with_suffix(".vrt")
        gdal.Translate(str(vrt),str(path.resolve()),format="VRT",outputSRS="EPSG:4326")
        return vrt
    if source["hashDomain"]=="GMT classic NetCDF":
        return gmt_grid(path,source)
    if "member" in source:
        import shutil
        partial = raster.with_suffix(".partial")
        if source["hashDomain"] == "7z":
            # Extract only the exact member to stdout; never expand archive
            # paths or allow arbitrary archive contents to create files.
            with partial.open("wb") as out:
                subprocess.run(["bsdtar","-xOf",str(path.resolve()),"--",source["member"]],
                               stdout=out,check=True)
        else:
            with zipfile.ZipFile(path) as z, z.open(source["member"]) as stream, partial.open("wb") as out:
                shutil.copyfileobj(stream,out)
        with raster.with_suffix(".partial").open("rb") as f:
            if hashlib.file_digest(f,"sha256").hexdigest()!=source["rasterSha256"]:
                raise ValueError("Unexpected GeoTIFF member")
        raster.with_suffix(".partial").replace(raster)
        if shared:
            archives[source["sha256"]] = path
        else:
            path.unlink()
        return raster
    return path


def reviewed_bag(path, source, work):
    """Use only the audited elevation band, with no vertical reprojection."""
    from osgeo import gdal, osr
    gdal.UseExceptions()
    ds = gdal.Open(str(path))
    band = ds.GetRasterBand(1)
    sr = ds.GetSpatialRef()
    horizontal = osr.SpatialReference()
    horizontal.ImportFromEPSG(4326)
    vertical = sr.GetAttrValue("VERT_CS") if sr else None
    if sr:
        sr = sr.Clone()
        sr.StripVertical()
        sr.SetAxisMappingStrategy(osr.OAMS_TRADITIONAL_GIS_ORDER)
    horizontal.SetAxisMappingStrategy(osr.OAMS_TRADITIONAL_GIS_ORDER)
    # Legacy SHOM files encode WGS84 with a rounded inverse flattening
    # and a non-authority WG84 name. The pinned metadata explicitly
    # identifies the same WGS84 horizontal datum. Never accept another CRS.
    legacy = (sr and sr.IsGeographic() and sr.GetAttrValue("DATUM")=="WGS_1984" and
              abs(sr.GetSemiMajor()-6378137)<.001 and
              abs(sr.GetInvFlattening()-298.257223563)<.00001 and
              abs(sr.GetAngularUnits()-(math.pi/180))<1e-12 and
              sr.GetAttrValue("PRIMEM",0)=="Greenwich" and
              float(sr.GetAttrValue("PRIMEM",1))==0.0)
    if (ds.GetDriver().ShortName != "BAG" or ds.RasterCount != 2 or
            not sr or (not sr.IsSame(horizontal) and not legacy) or
            vertical not in ("MSL","NM") or
            band.DataType != gdal.GDT_Float32 or band.GetNoDataValue() != source["noData"]):
        raise ValueError("Unexpected reviewed BAG layout")
    out = work/(source["dataset"]+".tif")
    result = gdal.Translate(str(out),ds,format="GTiff",bandList=[1],
                            outputSRS="EPSG:4326",creationOptions=["TILED=YES","COMPRESS=DEFLATE"])
    result = None
    return out


def reviewed_hr_netcdf(path, source, work):
    """Select a pinned EMODnet HR numeric elevation variable, not previews."""
    from osgeo import gdal
    gdal.UseExceptions()
    ds = gdal.Open(f'NETCDF:"{path.resolve()}":elevation')
    b = ds.GetRasterBand(1)
    grid = source["hrNetcdf"]
    sr = ds.GetSpatialRef()
    if (ds.RasterCount != 1 or b.DataType != gdal.GDT_Float32 or
            not sr or not sr.IsGeographic() or abs(sr.GetSemiMajor()-6378137)>.001 or
            abs(sr.GetInvFlattening()-298.257223563)>.00001 or
            (ds.RasterXSize,ds.RasterYSize)!=tuple(grid[6:]) or
            any(abs(a-c)>1e-8 for a,c in zip(ds.GetGeoTransform(),grid[:6])) or
            b.GetNoDataValue() is None or not math.isnan(b.GetNoDataValue()) or
            b.GetUnitType()!="m" or b.GetMetadataItem("sdn_parameter_urn")!="SDN:P01::HGHTALAT" or
            ds.GetMetadataItem("NC_GLOBAL#institution")!="On behalf of the EMODnet project, http://www.emodnet-bathymetry.eu/."):
        raise ValueError("Unexpected EMODnet high resolution elevation variable")
    # The CF ellipsoid label does not define the vertical reference;
    # the independently reviewed EMODnet product record and SeaDataNet
    # parameter do. Assign horizontal WGS84 only, never shift Z.
    out = work/(source["dataset"]+".tif")
    result=gdal.Translate(str(out),ds,format="GTiff",outputSRS="EPSG:4326",
                          creationOptions=["TILED=YES","COMPRESS=DEFLATE"])
    result=None
    return out


def vector_grid(path, source, work):
    # Rebuild from the verified archive. Never trust a cached derivative.
    from osgeo import gdal
    gdal.UseExceptions()
    vector = source["vector"]
    raw = str(path.resolve())
    if "member" in vector:
        raw = "/vsizip/{" + raw + "}/" + vector["member"]
    out = work / (source["dataset"]+".gpkg")
    ds = gdal.VectorTranslate(str(out), raw, format="GPKG",
        layers=[vector["layer"]], layerName="contours", dstSRS="EPSG:4326",
        selectFields=[vector["field"]], spatFilter=source["bounds"],
        options=["-spat_srs","EPSG:4326","-nlt","PROMOTE_TO_MULTI"])
    if not ds or ds.GetLayer(0).GetFeatureCount() == 0:
        raise ValueError("No vector contours in reviewed footprint")
    ds = None
    return out


def archived_raster(path, source):
    """Open one reviewed GDAL raster dataset inside a pinned ZIP archive."""
    from osgeo import gdal, osr
    gdal.UseExceptions()
    spec = source["archiveRaster"]
    raw = "/vsizip/{" + str(path.resolve()) + "}/" + spec["member"]
    ds = gdal.Open(raw)
    reference = osr.SpatialReference()
    reference.SetFromUserInput(source["horizontalDatum"])
    band = ds.GetRasterBand(1) if ds else None
    actual = ds.GetSpatialRef() if ds else None
    expected_nodata = source["noData"]
    if (not ds or ds.GetDriver().ShortName != spec["driver"] or
            ds.RasterCount != 1 or (ds.RasterXSize, ds.RasterYSize) != tuple(spec["size"]) or
            any(abs(a-b) > 1e-7 for a,b in zip(ds.GetGeoTransform(), spec["geoTransform"])) or
            not actual or not actual.IsSame(reference) or
            band.DataType != gdal.GDT_Float32 or
            band.GetMaskFlags() != gdal.GMF_NODATA or
            not math.isclose(band.GetNoDataValue(), expected_nodata, rel_tol=1e-7)):
        raise ValueError("Unexpected archived raster dataset")
    low, high = band.ComputeRasterMinMax(False)
    if (not math.isfinite(low) or not math.isfinite(high) or
            low < spec["valueRange"][0] or high > spec["valueRange"][1] or high > 0):
        raise ValueError("Unexpected archived raster elevations")
    ds = None
    return raw


def xyz_grid(path, source, work):
    """Decimate a reviewed, sparse XYZ pixel lattice without filling holes."""
    from itertools import islice
    import shutil
    import numpy as np
    from osgeo import gdal, osr
    gdal.UseExceptions()
    spec = source["xyzArchive"]
    left, bottom, right, top = spec["projectedBounds"]
    step = spec["step"]
    width, height = (right-left-1)//step+1, (top-bottom-1)//step+1
    if not (1 <= step <= 100 and 0 < width*height <= 25000000):
        raise ValueError("Invalid XYZ output grid")
    values = np.full((height,width),np.nan,dtype=np.float32)
    with zipfile.ZipFile(path) as archive:
        for member in spec["members"]:
            with tempfile.TemporaryFile(dir=work) as nested:
                with archive.open(member+".zip") as compressed:
                    shutil.copyfileobj(compressed,nested)
                nested.seek(0)
                with zipfile.ZipFile(nested) as grid, grid.open(member) as lines:
                    while batch := list(islice(lines,100000)):
                        rows = np.loadtxt(batch,dtype=np.float64,ndmin=2)
                        if rows.shape[1] != 3 or not np.isfinite(rows).all():
                            raise ValueError("Invalid XYZ sample")
                        x,y,z = rows.T
                        ix,iy = x-left-.5,top-y-.5
                        if (not np.equal(ix,np.floor(ix)).all() or
                            not np.equal(iy,np.floor(iy)).all() or
                            (ix<0).any() or (iy<0).any() or
                            (ix>=right-left).any() or (iy>=top-bottom).any() or
                            (np.abs(z)>12000).any()):
                            raise ValueError("XYZ sample outside reviewed lattice")
                        keep=(ix%step==0)&(iy%step==0)
                        col,row=(ix[keep]//step).astype(int),(iy[keep]//step).astype(int)
                        z=z[keep].astype(np.float32)
                        if len(np.unique(row*width+col)) != len(row):
                            raise ValueError("Duplicate XYZ sample")
                        previous=values[row,col]
                        if np.any(np.isfinite(previous)&(previous!=z)):
                            raise ValueError("Conflicting XYZ sample")
                        values[row,col]=z
    if not np.isfinite(values).any():
        raise ValueError("Empty reviewed XYZ grid")
    out=work/(source["dataset"]+".tif")
    ds=gdal.GetDriverByName("GTiff").Create(str(out),width,height,1,gdal.GDT_Float32,
                                            options=["TILED=YES","COMPRESS=DEFLATE"])
    sr=osr.SpatialReference()
    sr.SetFromUserInput(source["horizontalDatum"])
    ds.SetSpatialRef(sr)
    ds.SetGeoTransform((left+.5-step/2,step,0,top-.5+step/2,0,-step))
    rb=ds.GetRasterBand(1)
    rb.SetNoDataValue(float("nan"))
    rb.WriteArray(values)
    rb=None
    ds=None
    return out


def xyz_file_grid(path, source, work):
    """Rasterize a pinned sparse XYZ lattice without interpolating its gaps."""
    from itertools import islice
    import numpy as np
    from osgeo import gdal, osr
    gdal.UseExceptions()
    spec = source["xyzFile"]
    left, bottom = spec["origin"]
    width, height = spec["size"]
    step = spec["step"]
    point_count = spec["pointCount"]
    if (type(width) is not int or type(height) is not int or
            type(point_count) is not int or not (1 <= step <= 100) or
            min(width, height, point_count) <= 0 or width*height > 25000000 or
            point_count > width*height):
        raise ValueError("Invalid direct XYZ output grid")
    values = np.full((height,width),np.nan,dtype=np.float32)
    count = 0
    with path.open("rb") as lines:
        while batch := list(islice(lines,100000)):
            rows = np.loadtxt(batch,dtype=np.float64,ndmin=2)
            if rows.shape[1] != 3 or not np.isfinite(rows).all():
                raise ValueError("Invalid direct XYZ sample")
            x,y,z = rows.T
            colf,rowf = (x-left)/step,(y-bottom)/step
            col,bottom_row=np.rint(colf).astype(int),np.rint(rowf).astype(int)
            row=height-1-bottom_row
            if (not np.allclose(colf,col,rtol=0,atol=1e-5) or
                    not np.allclose(rowf,bottom_row,rtol=0,atol=1e-5) or
                    (col<0).any() or (row<0).any() or
                    (col>=width).any() or (row>=height).any() or
                    (np.abs(z)>12000).any() or
                    (spec.get("negativeOnly",False) and (z>=0).any())):
                raise ValueError("Direct XYZ sample outside reviewed lattice")
            if len(np.unique(row*width+col)) != len(row):
                raise ValueError("Duplicate direct XYZ sample")
            previous=values[row,col]
            z=z.astype(np.float32)
            if np.any(np.isfinite(previous)&(previous!=z)):
                raise ValueError("Conflicting direct XYZ sample")
            values[row,col]=z
            count += len(row)
    if count != point_count or np.count_nonzero(np.isfinite(values)) != point_count:
        raise ValueError("Unexpected direct XYZ sample count")
    out=work/(source["dataset"]+".tif")
    ds=gdal.GetDriverByName("GTiff").Create(str(out),width,height,1,gdal.GDT_Float32,
                                            options=["TILED=YES","COMPRESS=DEFLATE"])
    sr=osr.SpatialReference()
    sr.SetFromUserInput(source["horizontalDatum"])
    ds.SetSpatialRef(sr)
    ds.SetGeoTransform((left-step/2,step,0,bottom+(height-1)*step+step/2,0,-step))
    rb=ds.GetRasterBand(1)
    rb.SetNoDataValue(float("nan"))
    rb.WriteArray(values)
    rb=None
    ds=None
    return out


def esri_ascii_grid(path, source, work):
    """Decimate original ESRI-ASCII cells while streaming a large zip member."""
    import numpy as np
    from osgeo import gdal, osr
    gdal.UseExceptions()
    spec = source["esriAsciiArchive"]
    step = spec["step"]
    if type(step) is not int or not (1 <= step <= 100):
        raise ValueError("Invalid ESRI-ASCII sampling step")
    digest = hashlib.sha256()
    with zipfile.ZipFile(path) as archive, archive.open(spec["member"]) as lines:
        header = {}
        for _ in range(6):
            raw = lines.readline()
            digest.update(raw)
            fields = raw.decode("ascii").split()
            if len(fields) != 2:
                raise ValueError("Invalid ESRI-ASCII header")
            header[fields[0].lower()] = float(fields[1])
        required = {"ncols", "nrows", "xllcorner", "yllcorner", "cellsize", "nodata_value"}
        if set(header) != required:
            raise ValueError("Unexpected ESRI-ASCII header")
        cols, rows = int(header["ncols"]), int(header["nrows"])
        if (header["ncols"] != cols or header["nrows"] != rows or
                header["cellsize"] != 1 or header["nodata_value"] != source["noData"] or
                [header["xllcorner"], header["yllcorner"], cols, rows] != spec["grid"] or
                min(cols, rows) <= 0 or max(cols, rows) > 100000 or
                cols * rows > 1500000000):
            raise ValueError("Unexpected ESRI-ASCII grid")
        width, height = (cols - 1) // step + 1, (rows - 1) // step + 1
        if width*height > 60000000:
            raise ValueError("ESRI-ASCII decimated grid exceeds sample limit")
        values = np.empty((height, width), dtype=np.float32)
        count = row_count = 0
        for row, raw in enumerate(lines):
            row_count = row + 1
            digest.update(raw)
            if row >= rows:
                raise ValueError("Extra ESRI-ASCII rows")
            if row % step:
                continue
            samples = np.fromstring(raw, sep=" ", dtype=np.float32)
            if len(samples) != cols:
                raise ValueError("Invalid ESRI-ASCII row")
            selected = samples[::step]
            valid = selected != source["noData"]
            if not np.isfinite(selected[valid]).all() or (np.abs(selected[valid]) > 12000).any():
                raise ValueError("Invalid ESRI-ASCII elevation")
            values[count] = selected
            count += 1
        if row_count != rows or count != height or digest.hexdigest() != source["rasterSha256"]:
            raise ValueError("Unexpected ESRI-ASCII member")
    out = work / (source["dataset"] + ".tif")
    ds = gdal.GetDriverByName("GTiff").Create(str(out), width, height, 1, gdal.GDT_Float32,
                                                options=["TILED=YES", "COMPRESS=DEFLATE"])
    sr = osr.SpatialReference()
    sr.SetFromUserInput(source["horizontalDatum"])
    ds.SetSpatialRef(sr)
    left, bottom = header["xllcorner"], header["yllcorner"]
    top = bottom + rows
    ds.SetGeoTransform((left + .5 - step / 2, step, 0, top - .5 + step / 2, 0, -step))
    band = ds.GetRasterBand(1)
    band.SetNoDataValue(source["noData"])
    band.WriteArray(values)
    band = None
    ds = None
    return out


def acquire_sources(cache, sources, refresh):
    # GMT files are independent single streams. Keep archive extraction
    # and GDAL plane validation sequential to bound scratch space and RAM.
    ids = [s["dataset"] for s in sources]
    if len(ids) != len(set(ids)):
        raise ValueError("Duplicate depth source")
    with ThreadPoolExecutor(max_workers=3) as pool:
        pending = {s["dataset"]: pool.submit(acquire, cache, s, refresh)
                   for s in sources if s["hashDomain"] == "GMT classic NetCDF"}
        archives = {}
        for source in sources:
            key = source["dataset"]
            path = pending[key].result() if key in pending else acquire(cache, source, refresh, archives)
            print(f"Verified {key}", flush=True)
            yield source, path
        for archive in archives.values():
            archive.unlink()


def main(work):
    parser = argparse.ArgumentParser()
    parser.add_argument("market",choices=("australia","japan","europe"))
    parser.add_argument("catalog",type=Path)
    parser.add_argument("--cache",type=Path,default=Path("cache/depth"))
    parser.add_argument("--exe",default="./osea-bathymetry")
    parser.add_argument("--local-evaluation",action="store_true",
                        help="Include research grids excluded by the publication verifier")
    parser.add_argument("--refresh",action="store_true")
    parser.add_argument("--update-models",action="store_true",
                        help="Add missing groups and recompute overlapping modeled attachments")
    args = parser.parse_args()
    args.cache.mkdir(parents=True,exist_ok=True)
    # Both evaluation and release jobs can target the same directory. Guard
    # shared VRTs, block staging and catalog replacement on POSIX workers.
    with ExitStack() as locks:
        if os.name == "posix":
            import fcntl
            directories = {args.cache.resolve(), args.catalog.resolve().parent}
            for directory in sorted(directories):
                fd = os.open(directory, os.O_RDONLY | os.O_DIRECTORY)
                locks.callback(os.close, fd)
                fcntl.flock(fd, fcntl.LOCK_EX)
        generate(args, work)


def affected_sources(sources, catalog):
    """Follow physical tile co-ownership when introducing a new masked grid."""
    headers = catalog.get("hydrography", {})
    def changed(source):
        previous = headers.get(source["dataset"])
        return previous is None or {
            k:v for k,v in previous.items() if k != "processingSha256"
        } != source
    selected = {s["dataset"] for s in sources if changed(s)}
    masks = [s for s in sources if s["dataset"] in selected and s.get("validFootprint")]
    groups = []
    for tile in catalog["tiles"]:
        depth = tile.get("depth")
        if not depth:
            continue
        ids = set(depth["sources"]) if "sources" in depth else {depth["source"]}
        if any(headers[key].get("kind") != "modeled" for key in ids):
            continue
        groups.append(ids)
        band = catalog["assets"][tile["pack"]]["band"]
        step = catalog["bands"][band-1]["grid"]
        _, x, y = tile["id"].removesuffix(".osea").split("_")
        x, y = int(x)/1e7, int(y)/1e7
        for source in masks:
            w,s,e,n = source["bounds"]
            if source["bands"][band-1] and x<e and y<n and x+step>w and y+step>s:
                selected.update(ids)
    while True:
        size = len(selected)
        for ids in groups:
            if ids & selected:
                selected.update(ids)
        if len(selected) == size:
            break
    if selected - {s["dataset"] for s in sources}:
        raise ValueError("Missing or disabled model co-owner")
    return [s for s in sources if s["dataset"] in selected], sorted(selected & headers.keys())


# Prefer regional and local grids over broad contextual fallbacks.
# Within an input group retain the reviewed source order; different
# vertical datums remain independent, never blended.
SOURCE_PRIORITY = {"UK_JNCC":-1, "DE_FEHMARN":0, "ES_SOCIB":0, "NL_RWS_GRIDS":0,
            "DE_BAW_TRAVE":0, "EMODNET_HR":0, "EU_TRILAWATT":1, "DE_BSH_BALTIC_10M":1, "DE_BSH":2, "NO_KARTVERKET":2, "FI_SYKE":3,
            "AU_IMAS_COMPOSITE":1, "GMRT":3.5, "EMODNET":4, "GEBCO_FALLBACK":5}


def source_priority(s):
    if s["switch"] == "GMRT":
        # In Japan only verified offshore multibeam pixels at >=200 m
        # are admitted ahead of the mixed native/upsampled GtTM model.
        if s["region"] == "japan":
            return -1
        if s["region"] == "australia":
            return 2.5
    if s["dataset"] == "ga-australia-2026":
        return 3
    return SOURCE_PRIORITY.get(s["switch"],0)


def generate(args, work):
    enabled = lambda key: os.environ.get("OSEA_ENABLE_"+key,"ON")=="ON"
    options = {name:enabled("DEPTH_"+name.upper()) for name in ("contours","areas")}
    if not enabled("BATHYMETRY") or not any(options.values()):
        return
    spec = []
    sources = [s for s in json.loads(REGISTRY.read_text())
               if s["region"] == args.market and s["redistribution"] == "approved"
               and s["navigationSuitable"] is False
               and (not s.get("localOnly") or args.local_evaluation)
               and ("vector" not in s or options["contours"])
               and enabled(s["switch"])]
    sources.sort(key=source_priority)
    rebuild = []
    if getattr(args,"update_models",False):
        sources, rebuild = affected_sources(sources, json.loads(args.catalog.read_text()))
    for source, path in acquire_sources(args.cache, sources, args.refresh):
        if "vector" in source:
            path = vector_grid(path,source,work)
        elif "archiveRaster" in source:
            path = archived_raster(path,source)
        elif source.get("hrNetcdf"):
            path = reviewed_hr_netcdf(path,source,work)
        elif source.get("bagMember"):
            path = reviewed_bag(path,source,work)
        elif "netcdfSlice" in source:
            path = reviewed_slice(path,source,work)
        elif "xyzArchive" in source:
            path = xyz_grid(path,source,work)
        elif "xyzFile" in source:
            path = xyz_file_grid(path,source,work)
        elif "esriAsciiArchive" in source:
            path = esri_ascii_grid(path,source,work)
        processing = json.dumps([source,options],sort_keys=True).encode()
        source["processingSha256"]=hashlib.sha256(processing+b"".join(
            (ROOT/name).read_bytes() for name in ("generator/bathymetry.cpp",
            "generator/hydro_attach.hpp","generator/hydro_raster.hpp","generator/hydro_topology.hpp","include/osea/hydro.hpp","tools/bathymetry.py"))).hexdigest()
        spec.append({"path":str(path),"metadata":source})
    if spec:
        subprocess.run([args.exe,str(args.catalog)],input=json.dumps(dict(options,sources=spec,rebuild=rebuild,cache=str(args.cache/"blocks"),refresh=args.refresh)),
                       text=True,check=True)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        main(Path(tmp))
