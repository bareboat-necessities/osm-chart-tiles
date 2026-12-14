"""Resolve topology before clipping. All overlays use the OSM E7 grid."""

import math
from functools import lru_cache
import numpy as np
import shapely as s
from shapely.geometry import shape, box, Polygon, LineString, Point

from pyproj import Transformer
from sources import config, digest

GRID = 1e-7


def parts(g, d):
    if g.is_empty:
        return
    if hasattr(g, "geoms"):
        for h in g.geoms:
            yield from parts(h, d)
    elif s.get_dimensions(g) == d:
        yield g


def union(gs):
    return s.union_all(list(gs), grid_size=GRID)


def polygons(g):
    if not g.is_valid:
        g = s.make_valid(g)
    if g.geom_type in ("Polygon", "MultiPolygon"):
        return s.set_precision(g, GRID)
    return union(parts(g, 2)) if s.get_dimensions(g) == 2 else Polygon()


def cut(g, rect):
    return s.intersection(g, rect, grid_size=GRID)


def tiles(bounds, step=0.25):
    x, y, u, v = bounds
    for i in range(math.floor(x / step), math.ceil(u / step)):
        for j in range(math.floor(y / step), math.ceil(v / step)):
            yield (i * step, j * step, (i + 1) * step, (j + 1) * step)


def owns(b, p):
    return b[0] <= p.x < b[2] and b[1] <= p.y < b[3]


def tile_id(b):
    return f"{round(b[0]*1e7)}_{round(b[1]*1e7)}"


def project(bounds):
    x, y, u, v = bounds
    t = Transformer.from_crs(
        "EPSG:4326",
        f"+proj=aeqd +lat_0={(y+v)/2} +lon_0={(x+u)/2} +datum=WGS84 +units=m",
        always_xy=True,
    )
    return lambda geom: s.transform(geom, t.transform, interleaved=False)


@lru_cache(5)
def index(path):
    # SHX offsets are big-endian 16-bit word counts. Read only the record envelopes.
    offsets = (
        np.memmap(path.with_suffix(".shx"), dtype=">u4", mode="r", offset=100)
        .reshape(-1, 2)[:, 0]
        .astype("int64")
        * 2
        + 12
    )
    data = np.memmap(path, dtype="uint8", mode="r")
    return np.ascontiguousarray(data[offsets[:, None] + np.arange(32)]).view("<f8")


def window_cut(geom, window, frame):
    # Insert exact grid-edge crossings on the original segment before the
    # padded clip can round either endpoint differently on neighbouring jobs.
    # make_valid can return an area plus collapsed lines or points. Only
    # polygon components classify a surface. GEOS precision overlays require
    # a uniform dimension, including after nodes are inserted on the frame.
    if geom.geom_type == "GeometryCollection":
        geom = polygons(geom)
    if frame is not None and geom.intersects(frame):
        geom = s.difference(geom, frame, grid_size=GRID)
        if geom.geom_type == "GeometryCollection":
            geom = polygons(geom)
    return cut(geom, window)


def base_land(path, window, frame=None):
    import fiona

    x, y, u, v = window.bounds
    a, b, c, d = index(path).T
    ids = np.flatnonzero((a < u) & (b < v) & (c > x) & (d > y))
    items = []
    with fiona.open(path) as src:
        for i in ids:
            g = shape(src[int(i)].geometry)
            # Cut global shapefile pieces down before their overlapping margins are dissolved.
            if not g.is_valid:
                g = s.make_valid(g)
            items.extend(parts(window_cut(g, window, frame), 2))
    return polygons(union(items))


def island_land(window, islands, waters, frame=None):
    """Keep fine water features inside a larger island and islands in larger water."""
    if not islands:
        return Polygon()
    tree = s.STRtree(waters)
    dry = []
    for island in islands:
        # Compare complete source areas, never the clipped parts. A lagoon
        # surrounds Venezia, whose place polygon in turn encloses canals.
        area = island.area
        cuts = [
            window_cut(waters[i], window, frame)
            for i in tree.query(island, predicate="intersects")
            if waters[i].area < area
        ]
        g = polygons(window_cut(island, window, frame))
        if cuts:
            g = s.difference(g, polygons(union(cuts)), grid_size=GRID)
        dry.append(g)
    return polygons(union(dry))


class Geography:
    def __init__(self, cache):
        self.paths = []
        for item in config("basemap")["levels"].values():
            for name, h in item["components"].items():
                p = cache / "shp" / name
                if digest(p) != h:
                    raise ValueError("unverified basemap: " + name)
                if p.suffix == ".shp":
                    self.paths.append(p)
        if len(self.paths) != 5:
            raise ValueError("five resolutions required")

    def compose(self, window, water, islands, frame=None):
        wet = polygons(union(window_cut(g, window, frame) for g in water))
        dry = island_land(window, islands, water, frame)
        levels = []
        for path in self.paths:
            land = base_land(path, window, frame)
            land = polygons(union([s.difference(land, wet, grid_size=GRID), dry]))
            sea = polygons(s.difference(window, land, grid_size=GRID))
            levels.append((land, sea))
        return levels


def partition(land, rect):
    dry = polygons(cut(land, rect))
    wet = polygons(s.difference(rect, dry, grid_size=GRID))
    if (
        abs(wet.area + dry.area - rect.area) > 1e-11
        or dry.intersection(wet).area > 1e-11
    ):
        raise ValueError("surface partition failed")
    return dry, wet


def offshore(rect, land, hazards, model):
    if model is None or any(rect.distance(h) < 0.25 for h in hazards):
        return False
    # 0.25 degree buffer is at least 10 km throughout the released regions.
    pad = rect.buffer(0.25).envelope
    if pad.intersects(land) or not box(*model.bounds).covers(pad):
        return False
    w = model.window(*pad.bounds)
    values = model.read(1, window=w, masked=True)
    return bool(
        values.size
        and not values.mask.any()
        and np.isfinite(values).all()
        and values.max() < -200
    )
