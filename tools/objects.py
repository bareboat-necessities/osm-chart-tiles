"""Disk-backed typed OSM revision merge and strict multipolygon resolution."""

import json, sqlite3
import osmium
from shapely.ops import polygonize_full
from spatial import *


def is_water(t):
    return (
        t.get("natural") == "water"
        or t.get("waterway")
        in ("riverbank", "dock", "canal", "river", "tidal_channel", "basin")
        or t.get("landuse") in ("reservoir", "basin")
        or t.get("water")
        in ("lagoon", "river", "canal", "basin", "dock", "lake", "reservoir")
    ) and t.get("area") != "no"


class Store:
    def __init__(self, path):
        self.db = sqlite3.connect(path)
        self.db.executescript("""
        PRAGMA cache_size=-32768;
        DROP TABLE IF EXISTS obj;
        CREATE TABLE obj(id TEXT PRIMARY KEY, rev INTEGER, tags TEXT, refs TEXT, src INTEGER, stamp TEXT) WITHOUT ROWID;
        """)

    def load(self, files, references_from=None):
        self.restricted = references_from is not None
        for source, f in enumerate(files):
            if source == references_from:
                self.db.executescript(
                    "DROP TABLE IF EXISTS temp.seed;"
                    "CREATE TEMP TABLE seed(id TEXT PRIMARY KEY) WITHOUT ROWID;"
                    "INSERT INTO seed SELECT id FROM obj WHERE tags<>'{}';"
                )
            with self.db:
                for o in osmium.FileProcessor(str(f)):
                    if o.is_node():
                        refs = [o.location.lon, o.location.lat]
                    elif o.is_way():
                        refs = ["n" + str(n.ref) for n in o.nodes]
                    else:
                        refs = [(m.type + str(m.ref), m.role) for m in o.members]
                    self.db.execute(
                        "INSERT INTO obj VALUES(?,?,?,?,?,?) ON CONFLICT(id) DO UPDATE SET rev=excluded.rev,tags=excluded.tags,refs=excluded.refs,src=excluded.src,stamp=excluded.stamp WHERE excluded.rev>obj.rev",
                        (
                            o.type_str() + str(o.id),
                            o.version,
                            json.dumps(dict(o.tags), sort_keys=True),
                            json.dumps(refs),
                            source,
                            o.timestamp.isoformat(),
                        ),
                    )

    def find(self, k):
        row = self.db.execute("SELECT tags,refs FROM obj WHERE id=?", (k,)).fetchone()
        if row is None:
            raise ValueError("missing-reference")
        return json.loads(row[0]), json.loads(row[1])

    def geometry(self, k, stack=(), linear=False):
        if k in stack or len(stack) > 16:
            raise ValueError("relation-cycle-or-depth")
        t, refs = self.find(k)
        if k.startswith("n"):
            return Point(refs)
        if k.startswith("w"):
            pts = [self.find(n)[1] for n in refs]
            if len(pts) < 2:
                raise ValueError("short-way")
            if (
                not linear
                and len(pts) > 3
                and refs[0] == refs[-1]
                and t.get("area") != "no"
                and not (
                    t.get("highway")
                    or t.get("natural") == "coastline"
                    or t.get("route")
                )
            ):
                g = Polygon(pts)
                if not g.is_valid:
                    raise ValueError("invalid-area")
                return g
            return LineString(pts)
        stack = (*stack, k)
        if t.get("type") in ("multipolygon", "boundary"):
            zones = []
            for inner in (False, True):
                lines = []
                nested = []
                for ref, role in refs:
                    if role not in ("", "outer", "inner") or (role == "inner") != inner:
                        continue
                    g = self.geometry(ref, stack, True)
                    if s.get_dimensions(g) == 2:
                        nested.append(g)
                    elif g.geom_type == "LineString":
                        lines.append(g)
                    else:
                        raise ValueError("invalid-ring-member")
                area, cuts, dangles, bad = polygonize_full(lines)
                if not (cuts.is_empty and dangles.is_empty and bad.is_empty):
                    raise ValueError("incomplete-ring")
                zones.append(union([*nested, *area.geoms]))
            if zones[0].is_empty or (
                not zones[1].is_empty and not zones[0].covers(zones[1])
            ):
                raise ValueError("uncontained-ring")
            g = zones[0].difference(zones[1])
            if g.is_empty or not g.is_valid:
                raise ValueError("invalid-relation")
            return g
        gs = [
            self.geometry(ref, stack, True)
            for ref, role in refs
            if not ref.startswith("n") and role not in ("stop", "platform")
        ]
        if not gs:
            raise ValueError("missing-route-geometry")
        return union(gs)

    def candidates(self):
        query = "SELECT * FROM obj WHERE tags<>'{}'"
        if self.restricted:
            query += " AND id IN (SELECT id FROM seed)"
        for k, v, t, refs, src, stamp in self.db.execute(query + " ORDER BY id"):
            yield k, json.loads(t), [
                v,
                src,
                stamp,
                json.loads(refs) if k[0] == "r" else [],
            ]
