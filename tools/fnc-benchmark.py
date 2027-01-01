# Copyright (c) 2026 Mikhail Grushinskiy
"""Run with python tools/fnc-benchmark.py catalog.json fnc-de.zip fnc-nl.zip (Shapely 2)."""
import json
import struct
import sys
import zipfile
from collections import Counter
from pathlib import Path

from shapely import Polygon, box, make_valid, union_all

windows = dict(Cuxhaven=(8.5,53.75), Kiel=(10,54.25), Rostock=(12,54), Helgoland=(7.75,54),
               Texel=(4.75,53), Zeeland=(3.75,51.5), Vlissingen=(3.5,51.25), Harlingen=(5.25,53),
               Amsterdam=(4.5,52.25), Rotterdam=(4,51.75), GermanWadden=(8.25,54.5),
               Elbe=(8.25,53.75), DutchWadden=(5,53), Baltic=(11.75,54),
               Rugen=(13.5,54.5), Bergen=(5,60.25), Venice=(12.25,45.25))


def parse(data):
    pos = 0
    masks = {98: [], 99: []}
    counts = Counter()
    if data[:8] != struct.pack('<HIH', 1, 8, 200):
        raise ValueError('expected SENC 200')
    while pos < len(data):
        kind, size = struct.unpack_from('<HI', data, pos)
        if size < 6 or pos + size > len(data):
            raise ValueError('invalid record')
        body = memoryview(data)[pos+6:pos+size]
        pos += size
        if kind in masks:
            n, = struct.unpack_from('<I', body)
            if len(body) != 4 + n*8 or n < 3:
                raise ValueError('bad coverage')
            masks[kind].append(make_valid(Polygon([(x,y) for y,x in struct.iter_unpack('<ff', body[4:])])))
        elif kind == 64:
            code, = struct.unpack_from('<H', body)
            counts['features'] += 1
            if code in (42,43):
                counts['areas' if code == 42 else 'contours'] += 1
        elif kind == 83:
            n, = struct.unpack_from('<I', body, 32)
            if len(body) != 36 + 12*n:
                raise ValueError('bad multipoint')
            counts['soundings'] += n
            counts['groups'] += 1
    return union_all(masks[98]).difference(union_all(masks[99])), counts


def main(catalog, *archives):
    data = json.loads(Path(catalog).read_bytes())
    result = {'catalogBytes': Path(catalog).stat().st_size,
              'packBytes': sum(a['bytes'] for a in data['assets'].values()),
              'depthBytes': sum(r.get('depth',{}).get('bytes',0) for r in data['tiles']),
              'complete': data.get('progress',{}).get('complete'), 'windows': {}}
    charts = []
    for path in archives:
        with zipfile.ZipFile(path) as z:
            totals = Counter(archiveBytes=Path(path).stat().st_size)
            for info in z.infolist():
                totals['rawBytes'] += info.file_size
                if info.filename.upper().endswith('.S57'):
                    shape, counts = parse(z.read(info))
                    totals.update(counts)
                    totals['charts'] += 1
                    charts.append((shape, info.compress_size, counts))
            result[Path(path).name] = totals
    tiles = []
    for row in data['tiles']:
        band, west, south = row['id'].split('.')[0].split('_')
        x, y = int(west)/1e7, int(south)/1e7
        step = [15,5,1.25,.25][int(band[1:])-1]
        tiles.append((box(x,y,x+step,y+step), box(*row['display']), row))
    for name, (x,y) in windows.items():
        view = box(x,y,x+.25,y+.25)
        selected = [(shape, size, counts) for shape,size,counts in charts if shape.intersection(view).area]
        local = [r for b,d,r in tiles if b.intersection(view).area]
        reach = [r for b,d,r in tiles if d.intersection(view).area or b.intersection(view).area]
        result['windows'][name] = dict(west=x, south=y,
            fncBytes=sum(s for _,s,_ in selected),
            fncWindowPercent=round(1600*union_all([b.intersection(view) for b,_,_ in selected]).area,3),
            fncWholeChartCounts=sum((c for _,_,c in selected),Counter()),
            depthBytes=sum(r.get('depth',{}).get('bytes',0) for r in local),
            depthWithReach=sum(r.get('depth',{}).get('bytes',0) for r in reach),
            geoBytes=sum(r['length'] for r in local),
            withReach=sum(r['length'] for r in reach),
            containingPacks=sum(data['assets'][p]['bytes'] for p in {r['pack'] for r in local}))
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main(*sys.argv[1:])
