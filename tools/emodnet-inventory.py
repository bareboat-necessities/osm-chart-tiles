# Copyright (c) 2026 Mikhail Grushinskiy
"""Intersect EMODnet HR footprints with retained physical OSEA detail cells.

This is a review queue. Never infer rights or download archives from WFS links.
"""
import argparse
import json
import math
from pathlib import Path
import subprocess
import tempfile
from osgeo import ogr

ROOT = Path(__file__).resolve().parents[1]
WFS = ("https://ows.emodnet-bathymetry.eu/wfs?service=WFS&version=2.0.0"
       "&request=GetFeature&typeNames=emodnet:hr_bathymetry_area"
       "&outputFormat=application/json&srsName=EPSG:4326")


def retained():
    coverage = json.loads((ROOT/'config/coverage.json').read_text())
    cuts = json.loads((ROOT/'config/detail-exclusions.json').read_text())
    return {(x, int(y)) for y, spans in coverage.items()
            for lo, hi in spans for x in range(lo, hi+1)} - {
                tuple(cell) for group in cuts.values() for cell in group}


def overlap(feature, wanted):
    shape = ogr.CreateGeometryFromJson(json.dumps(feature['geometry']))
    if not shape or shape.IsEmpty() or shape.GetDimension() != 2:
        raise ValueError('Invalid HR footprint')
    if not shape.IsValid():
        shape = shape.MakeValid()
        if shape.IsEmpty() or shape.GetDimension() < 2:
            return  # rounded footprint collapsed to a point or line
    w,e,s,n = shape.GetEnvelope()
    prepared=shape.CreatePreparedGeometry()
    if not (-180 <= w < e <= 180 and -90 <= s < n <= 90):
        raise ValueError('Invalid geographic bounds')
    for x in range(math.floor(w*4), math.ceil(e*4)):
        for y in range(math.floor(s*4), math.ceil(n*4)):
            if (x,y) not in wanted:
                continue
            ring = ogr.Geometry(ogr.wkbLinearRing)
            for i,j in ((0,0),(1,0),(1,1),(0,1),(0,0)):
                ring.AddPoint_2D((x+i)/4,(y+j)/4)
            tile = ogr.Geometry(ogr.wkbPolygon)
            tile.AddGeometry(ring)
            if not prepared.Intersects(tile):
                continue
            if prepared.Contains(tile):
                yield f"b4_{x*2500000}_{y*2500000}.osea"
                continue
            cut = shape.Intersection(tile)
            if cut is None:
                raise ValueError('Footprint intersection failed')
            if cut.GetDimension()==2 and cut.GetArea()>0:
                yield f'b4_{x*2500000}_{y*2500000}.osea'


def inventory(data, wanted):
    features = data['features']
    if not features or len(features)!=data['numberMatched'] or len(features)!=data['numberReturned']:
        raise ValueError('Incomplete WFS response')
    rows = {}
    for feature in features:
        props = feature['properties']
        key = props['download_url']
        row, cells = rows.setdefault(key, (props, set()))
        if props != row or props['resolution'] <= 0:
            raise ValueError('Conflicting HR metadata')
        cells.update(overlap(feature,wanted))
    for url,(props,cells) in sorted(rows.items()):
        yield dict(props, nominalMetresNS=round(1852/props['resolution'],2),
                   tiles=sorted(cells), eligible=False,
                   reason='Review license, survey, native resolution and datum' if cells
                   else 'No retained detail overlap')


if __name__=='__main__':
    ogr.UseExceptions()
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output',type=Path)
    parser.add_argument('--snapshot',type=Path)
    args=parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        path=args.snapshot or Path(tmp)/'hr.json'
        if not args.snapshot:
            subprocess.run(['curl','-fsSL','--proto','=https','--retry','3',
                            '--max-filesize','134217728',WFS,'-o',str(path)],check=True)
        rows=list(inventory(json.loads(path.read_text()),retained()))
        args.output.write_text(json.dumps(rows,indent=2,sort_keys=True)+'\n')
        print(len(rows),'unique products,',sum(bool(r['tiles']) for r in rows),'overlap')
