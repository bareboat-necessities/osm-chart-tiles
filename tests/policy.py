"""Unit checks for edge cases that do not require network or real source archives."""

import sys, unittest, tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import numpy as np
from shapely.geometry import box, Point
from model import (
    attributes,
    classify,
    components,
    lights,
    scales,
    chart_names,
    BINDINGS,
)
from objects import Store
from compare import changes
from references import collect
from generate import hazard_coverage
from sources import config
from spatial import offshore, partition, project


class Policy(unittest.TestCase):
    def test_mixed_harbour_site(self):
        # Porto di Ravenna r4820206 combines polygon and linear members.
        from shapely.geometry import GeometryCollection, LineString
        from codec import fragment

        site = GeometryCollection(
            [box(0.2, 0.2, 1.2, 0.6), LineString([(0.5, 0.8), (1.4, 0.8)])]
        )
        row = dict(
            id="r4820206/HarbourFacility",
            g=site,
            display=site.bounds,
            symbol=True,
            anchor=site.representative_point(),
        )
        tiles = [fragment(row, (i, 0, i + 1, 1)) for i in range(2)]
        self.assertEqual(sum(f["owner"] for f in tiles), 1)
        for f in tiles:
            self.assertEqual(f["id"], row["id"])
            self.assertEqual([path[0] for path in f["paths"]], [2, 1])
            self.assertTrue(f["edges"])
            for line in f["edges"]:
                self.assertFalse(line[1] == 10000000 and all(x == 0 for x in line[3::2]))

    def test_preservation_regressions(self):
        a = dict(
            candidates=1,
            retained=1,
            rejections={},
            families={"Berth": 1},
            mappedSource={"waterway": 1},
            unmappedPreserved={},
            preserved={"waterway": 1},
        )
        b = dict(
            candidates=1,
            retained=0,
            rejections={"missing-reference": 1},
            families={},
            mappedSource={},
            unmappedPreserved={},
            preserved={},
        )
        delta = changes({"port": a}, {"port": b})["regions"]["port"]
        self.assertEqual(delta["families"]["Berth"], -1)
        self.assertEqual(delta["rejections"]["missing-reference"], 1)
        self.assertEqual(changes({"port": a}, {"port": a})["regions"], {})
        with self.assertRaisesRegex(ValueError, "unaccounted source keys"):
            changes({"port": a}, {"port": dict(a, mappedSource={})})

    def test_missing_hazard_context(self):
        spec = config("europe-v1")["regions"]["offshore"]
        self.assertTrue(hazard_coverage(spec).covers(box(*spec["view"])))
        spec["inputs"].pop()
        self.assertIsNone(hazard_coverage(spec))
        self.assertIsNone(hazard_coverage({}))

    def test_water_context(self):
        class Model:
            bounds = (-180, -90, 180, 90)

            def window(self, *bounds):
                return bounds

            def read(self, *a, **kw):
                return self.values

        model = Model()
        area = box(3, 65, 3.25, 65.25)
        island = box(3.28, 65, 3.29, 65.01)
        distant = box(5, 65, 5.01, 65.01)
        model.values = np.ma.array([[-310.0, -420.0]])
        self.assertTrue(offshore(area, distant, [], model))
        self.assertFalse(offshore(area, island, [], model))
        self.assertFalse(offshore(area, distant, [Point(3.26, 65.1)], model))
        self.assertFalse(offshore(area, distant, [], None))
        model.values[0, 0] = -50
        self.assertFalse(offshore(area, distant, [], model))
        model.values[0, 0] = np.ma.masked
        self.assertFalse(offshore(area, distant, [], model))

    def test_island_channel(self):
        rect = box(12, 45, 12.25, 45.25)
        water = box(12.02, 45.02, 12.22, 45.22).difference(
            box(12.1, 45.1, 12.11, 45.11)
        )
        water = water.union(box(12.219, 45.103, 12.25, 45.10305))
        land, sea = partition(rect.difference(water), rect)
        self.assertTrue(land.covers(Point(12.105, 45.105)))
        self.assertTrue(sea.covers(Point(12.24, 45.10302)))
        self.assertAlmostEqual(land.union(sea).area, rect.area)

    def test_venice_island_overlays(self):
        from spatial import island_land

        lagoon = box(0, 0, 5, 5)
        island = box(1, 1, 4, 4)
        canal = box(0, 2, 5, 2.3)
        islet = box(2.1, 2.1, 2.2, 2.2)
        for window in (lagoon, box(2, 1.9, 3, 2.4)):
            dry = island_land(window, [island, islet], [lagoon, canal], window.boundary)
            self.assertTrue(dry.covers(Point(2.15, 2.15)))
            self.assertTrue(dry.covers(Point(2.15, 1.95)))
            self.assertFalse(dry.covers(Point(2.5, 2.15)))

    def test_water_within_an_island(self):
        # Four alternating levels, all encoded as direct members of one relation.
        import json

        db = Store(":memory:")
        db.load([])

        def add(key, tags, refs):
            db.db.execute(
                "INSERT INTO obj VALUES (?,1,?,?,0,'')",
                (key, json.dumps(tags), json.dumps(refs)),
            )

        refs = []
        for i in range(4):
            nodes = []
            for j, xy in enumerate(
                list(box(i, i, 10 - i, 10 - i).exterior.coords)[:-1]
            ):
                key = f"n{i*10+j}"
                add(key, {}, xy)
                nodes.append(key)
            add(f"w{i}", {}, nodes + [nodes[0]])
            refs.append([f"w{i}", "inner" if i % 2 else "outer"])
        add("r1", {"type": "multipolygon", "natural": "water"}, refs)
        water = db.geometry("r1")
        self.assertTrue(water.is_valid)
        self.assertEqual(
            [water.covers(Point(i + 0.5, 5)) for i in range(4)],
            [True, False, True, False],
        )
        self.assertAlmostEqual(water.area, 100 - 64 + 36 - 16)
        db.db.close()

    def test_revision_merge(self):
        with tempfile.TemporaryDirectory() as d:
            db = Store(Path(d) / "objects.sqlite")
            for version in [2, 1, 3, 1]:
                f = Path(d) / "source.osm"
                f.write_text(
                    f'<osm version="0.6"><node id="37" version="{version}" lon="1" lat="45"><tag k="ref" v="{version}"/></node></osm>'
                )
                db.load([f])
            self.assertEqual(db.find("n37")[0], {"ref": "3"})
            db.db.close()

    def test_regional_references_only(self):
        relation = '<relation id="55" version="2"><member type="way" ref="5" role="outer"/><tag k="type" v="multipolygon"/><tag k="boundary" v="marine_protected_area"/></relation>'
        with tempfile.TemporaryDirectory() as d:
            primary = Path(d) / "source.osm"
            region = Path(d) / "larger.osm"
            selected = Path(d) / "members.osm.pbf"
            primary.write_text('<osm version="0.6">' + relation + "</osm>")
            region.write_text(
                '<osm version="0.6"><node id="1" version="1" lon="1" lat="1"><tag k="leisure" v="marina"/></node>'
                '<node id="2" version="1" lon="2" lat="1"/><node id="3" version="1" lon="2" lat="2"/>'
                '<node id="4" version="1" lon="2" lat="9"><tag k="waterway" v="fuel"/></node>'
                '<way id="5" version="2"><nd ref="1"/><nd ref="2"/><nd ref="3"/><nd ref="1"/></way>'
                + relation
                + "</osm>"
            )
            stats = collect([primary], region, selected)
            self.assertEqual(stats["matchedRelations"], 1)
            db = Store(":memory:")
            db.load([primary, selected], references_from=1)
            self.assertAlmostEqual(db.geometry("r55").area, 0.5)
            self.assertEqual(db.find("n1")[0]["leisure"], "marina")
            self.assertEqual([k for k, _, _ in db.candidates()], ["r55"])
            with self.assertRaisesRegex(ValueError, "missing-reference"):
                db.find("n4")
            db.db.close()

    def test_restrictions(self):
        t = {
            "leisure": "nature_reserve",
            "anchoring": "no",
            "anchoring:conditional": "yes @ (May)",
            "fishing": "no",
            "entry": "no",
            "maxspeed:boat": "4 knots",
        }
        a = attributes("RestrictedArea", t)
        self.assertEqual(a["restriction"], [3, 7, 27])
        self.assertEqual(a["categoryOfRestrictedArea"], [4])
        self.assertEqual(attributes("RestrictedArea", {"protect_class": "2"}), {})

    def test_unknown_is_distinct(self):
        self.assertEqual(
            attributes("Bridge", {"bridge:movable": "no"})["openingBridge"], False
        )
        self.assertNotIn("openingBridge", attributes("Bridge", {}))
        self.assertEqual(
            attributes(
                "UnderwaterAwashRock",
                {"seamark:type": "rock", "seamark:rock:depth": "0"},
            )["valueOfSounding"],
            0,
        )
        self.assertNotIn(
            "valueOfSounding",
            attributes(
                "UnderwaterAwashRock",
                {"seamark:type": "rock", "seamark:rock:depth": "6 ft"},
            ),
        )
        self.assertNotIn(
            "SpanFixed", [k for k, a, p in components({"maxheight": "3"}, ["Bridge"])]
        )

    def test_local_names_and_waterfront_scale(self):
        names, keys = chart_names(
            {"name": "Venezia", "name:it": "Venezia", "name:en": "Venice"}
        )
        self.assertEqual(
            names,
            [
                {"name": "Venezia", "language": "ita", "nameUsage": 1},
                {"name": "Venice", "language": "eng", "nameUsage": 2},
            ],
        )
        self.assertEqual(keys, {"name", "name:it", "name:en"})
        self.assertEqual(BINDINGS["featureName"]["nameUsage"], [0, 1, [1, 2]])
        self.assertEqual(chart_names({"name": "Giudecca"})[0][0]["language"], "und")
        self.assertEqual(chart_names({"name:en": "Venice"})[0][0]["language"], "eng")
        self.assertEqual(chart_names({"name": "  "})[0], [])
        self.assertEqual(
            classify(
                {"natural": "water", "water": "lagoon", "name": "Laguna di Venezia"}
            ),
            ["SeaAreaNamedWaterArea"],
        )
        items = []
        for i, (width, kind) in enumerate(
            [
                (4, "Building"),
                (22, "Building"),
                (90, "Building"),
                (900, "LandArea"),
                (2100, "Canal"),
            ]
        ):
            g = box(0, 0, width, 3)
            items.append(
                dict(
                    osm=str(i),
                    g=g,
                    anchor=g.centroid,
                    attrs={},
                    tags={"name": "Local"} if i >= 3 else {},
                    **{"class": kind},
                )
            )
        scales(items, lambda g: g)
        self.assertEqual([r["scale"] for r in items[:3]], [7999, 29999, 59999])
        self.assertGreaterEqual(items[3]["scale"], 119999)
        self.assertGreaterEqual(items[4]["scale"], 59999)

    def test_context_on_both_sides(self):
        def run(reverse):
            items = []
            for i in range(24):
                p = Point(4.2498 + i * 0.00002, 52.1)
                items.append(
                    {
                        "class": "LateralBuoy",
                        "osm": str(i),
                        "anchor": p,
                        "g": p,
                        "attrs": {},
                        "tags": {"seamark:light:range": "18"} if i == 0 else {},
                    }
                )
            if reverse:
                items.reverse()
            scales(items, project((4, 52, 4.5, 52.25)))
            return {r["osm"]: r["scale"] for r in items}

        values = run(False)
        self.assertEqual(values, run(True))
        self.assertGreater(values["0"], values["12"])
        self.assertLess(values["12"], 89999)

    def test_approach_aids_and_names(self):
        def row(key, kind, geometry, **tags):
            return dict(
                osm=key,
                tags=tags,
                g=geometry,
                anchor=geometry.representative_point(),
                attrs={},
                **{"class": kind},
            )

        p = Point(25, 60.1)
        light = row("n1", "LightAllAround", p)
        buoy = row("n1", "LateralBuoy", p)
        other = row("n2", "CardinalBuoy", Point(24.999, 60.1))
        town = row("n3", "LandRegion", p, name="Helsinki", place="city")
        island = row(
            "w1", "LandArea", box(24.98, 60.09, 25.02, 60.11), name="Vallisaari"
        )
        shore = [row(f"w{i}", "ShorelineConstruction", p) for i in range(2, 50)]
        items = [light, buoy, other, island, town, *shore]
        scales(items, project((24.75, 60, 25.25, 60.25)))
        self.assertEqual(classify(town["tags"]), ["LandRegion"])
        self.assertEqual(classify(dict(town["tags"], boundary="administrative")), [])
        self.assertGreaterEqual(light["scale"], 90000)
        self.assertEqual(light["scale"], buoy["scale"])
        self.assertGreaterEqual(other["scale"], 45000)
        self.assertLess(other["scale"], light["scale"])
        self.assertGreaterEqual(town["scale"], 90000)
        self.assertGreaterEqual(island["scale"], 90000)
        self.assertTrue(all(r["scale"] < 22000 for r in shore))

    def test_no_nautical_inference(self):
        self.assertEqual(classify({"amenity": "fuel", "fuel:diesel": "yes"}), [])
        self.assertEqual(
            classify({"amenity": "fuel", "boat": "yes"}), ["SmallCraftFacility"]
        )
        self.assertNotIn(
            "Daymark",
            classify(
                {"seamark:type": "buoy_lateral", "seamark:topmark:shape": "cylinder"}
            ),
        )
        self.assertIn("Daymark", classify({"seamark:type": "daymark"}))
        self.assertIn(
            "osea:Nautical",
            classify({"seamark:type": "future-class", "building": "yes"}),
        )


if __name__ == "__main__":
    unittest.main()
