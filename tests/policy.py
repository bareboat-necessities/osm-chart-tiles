"""Unit checks for edge cases that do not require network or real source archives."""

import sys, unittest, tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from compare import changes
from references import collect
from native import classify, objects, dump, window
from shapely.geometry import box, Point, Polygon
from shapely.ops import unary_union
from xml.etree import ElementTree as ET
import json

READER = Path(sys.argv.pop(1))


def area(bounds):
    return list(box(*bounds).exterior.coords)


def geometry(row):
    parts = []
    for path in row["paths"]:
        if path[0] == 2:
            parts.append([])
        coords = [(x / 1e7, y / 1e7) for x, y in zip(path[1::2], path[2::2])]
        parts[-1].append(coords)
    return unary_union([Polygon(part[0], part[1:]) for part in parts])


class Policy(unittest.TestCase):
    def generate(self, items, view=(0, 0, 0.5, 0.25), land=(-1, -1, 1, 0.125)):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            report = window(root, [objects(root, items)], view, land)
            return dump(READER, root), report

    def test_elect_revisions_before_admission(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            old, new = root / "old.osm", root / "new.osm"
            old.write_text(
                '<osm version="0.6"><node id="1" version="1" lon="0.1" lat="0.15"><tag k="waterway" v="fuel"/></node><node id="2" version="1" lon="0.15" lat="0.15"/><way id="5" version="1"><nd ref="1"/><nd ref="2"/><tag k="waterway" v="fairway"/></way><way id="6" version="1"><nd ref="1"/><nd ref="2"/><tag k="route" v="ferry"/></way></osm>'
            )
            new.write_text(
                '<osm version="0.6"><node id="1" version="2" lon="0.11" lat="0.16"/><way id="6" version="2"><nd ref="1"/><nd ref="2"/></way></osm>'
            )
            for sources in ([old, new], [new, old]):
                window(root, sources)
                (feature,) = dump(READER, root, "--features-only")
                self.assertEqual(feature["id"], "w5/Fairway")
                self.assertEqual(feature["paths"][0][1:3], [1100000, 1600000])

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
            window(Path(d), [primary, selected], (1, 1, 1.25, 1.25), primary=1)
            (feature,) = dump(READER, Path(d), "--features-only")
            self.assertEqual(feature["id"], "r55/RestrictedArea")
            self.assertAlmostEqual(geometry(feature).area, 0.03125)

    def test_no_nautical_inference(self):
        self.assertNotIn(
            "SmallCraftFacility", classify({"amenity": "fuel", "fuel:diesel": "yes"})
        )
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

    def test_geographic_names(self):
        cases = [
            {
                "name": "Ладожское озеро",
                "name:ru": "Ладожское озеро",
                "name:en": "Lake Ladoga",
                "name:fi": "Laatokka",
            },
            {"name:el": "Κέρκυρα"},
            {"name:sr-Latn": "Šabac"},
            {"name:uk": "Київ"},
            {"name:pl": "Gdańsk"},
            {"name": "Göteborg"},
            {"name": "Åland"},
            {"name": "Venezia", "name:it": "Venezia", "name:en": "Venice"},
        ]
        rows, _ = self.generate(
            [
                ([(0.05 + i * 0.04, 0.145)], dict(place="city", **t))
                for i, t in enumerate(cases)
            ]
        )
        cities = [r for r in rows if r["type"] == "LandRegion"]
        self.assertEqual(len(cities), len(cases))
        for r in cities:
            tag = r["source"]
            a = r["attributes"]
            self.assertGreater(a["scaleMinimum"], 500000)
            self.assertEqual(a["featureName"][0]["nameUsage"], 1)
            self.assertEqual(
                {v["name"] for v in a["featureName"]},
                {v for k, v in tag.items() if k.startswith("name")},
            )
            if tag.get("name") == "Ладожское озеро":
                self.assertEqual(a["featureName"][0]["language"], "rus")

    def test_inside_water(self):
        points = [
            {"natural": "stone"},
            {"historic": "wreck"},
            {"natural": "rock"},
            {"waterway": "fairway"},
            {
                "seamark:type": "rock",
                "seamark:rock:depth": "0",
                "seamark:rock:water_level": "submerged",
            },
            {"amenity": "fuel"},
            {"leisure": "fishing"},
            {"ford": "yes"},
            {"whitewater": "put_in;egress"},
            {"waterway": "fuel"},
            {"man_made": "pier"},
            {"seamark:type": "buoy_lateral", "seamark:light:colour": "purple"},
            {"seamark:type": "rock", "seamark:rock:depth": "6 ft"},
        ]
        wet = [
            (
                area((0.02, 0.02, 0.47, 0.23)),
                {"natural": "water", "water": "lake", "name": "Lake"},
            )
        ]
        wet += [([(0.11 + i * 0.01, 0.1)], t) for i, t in enumerate(points)]
        wet += [
            ([(0.01, 0.01)], {"natural": "stone"}),
            ([(0.01, 0.01)], {"amenity": "fuel"}),
            ([(0.17, 0.1)], {"amenity": "bench"}),
        ]
        rows, report = self.generate(wet, land=(-1, -1, 1, 1))
        nodes = {r["id"].split("/")[0]: r for r in rows if r["id"].startswith("n")}
        self.assertEqual(len(nodes), len(points))
        for r in nodes.values():
            if r["type"] == "UnderwaterAwashRock":
                if r["source"]["seamark:rock:depth"] == "0":
                    self.assertEqual(r["attributes"]["valueOfSounding"], 0)
                    self.assertEqual(r["attributes"]["waterLevelEffect"], 3)
                else:
                    self.assertNotIn("valueOfSounding", r["attributes"])
        self.assertIn("seamark:light:colour=purple", report["unknown"])
        self.assertEqual(sum(r["type"] == "osea:FuelLocation" for r in rows), 1)
        self.assertEqual(sum(r["type"] == "SmallCraftFacility" for r in rows), 1)
        self.assertTrue(
            all(
                not r["attributes"]["osea:reducePattern"]
                for r in rows
                if r["type"] == "UnsurveyedArea"
            )
        )

    def test_disconnected_channel_crossings(self):
        # Dry basemap and no water polygon. Only actual channel crossings
        # should supply the missing marine context for these three bridges.
        rows, _ = self.generate(
            [
                ([(0.02, 0.1), (0.08, 0.1)], {"waterway": "river"}),
                ([(0.14, 0.1), (0.2, 0.1)], {"waterway": "canal"}),
                ([(0.05, 0.08), (0.05, 0.12)], {"bridge": "yes"}),
                ([(0.11, 0.08), (0.11, 0.12)], {"bridge": "yes"}),
                ([(0.17, 0.08), (0.17, 0.12)], {"bridge": "yes"}),
            ],
            land=(-1, -1, 1, 1),
        )
        self.assertEqual(
            {r["id"] for r in rows if r["type"] == "Bridge"},
            {"w3/Bridge", "w5/Bridge"},
        )

    def test_water_crossings(self):
        rows, _ = self.generate(
            [
                (
                    area((0.02, 0.02, 0.48, 0.2)),
                    {"natural": "water", "water": "lake"},
                ),
                (
                    [(0.01, 0.1), (0.49, 0.1)],
                    {"power": "cable", "layer": "-1", "name": "Валаам - Ляскеля"},
                ),
                ([(0.03, 0.01), (0.12, 0.01)], {"power": "cable"}),
                ([(0.05, 0.1), (0.08, 0.1)], {"telecom": "cable"}),
                ([(0.09, 0.08)], {"highway": "ford"}),
            ],
            land=(-1, -1, 1, 1),
        )
        crossings = [r for r in rows if r["type"] == "osea:CableCrossing"]
        self.assertEqual(len(crossings), 3)
        power = [r for r in crossings if r["source"].get("power")]
        self.assertEqual(len(power), 2)
        self.assertEqual(len({r["id"] for r in power}), 1)
        self.assertTrue(all(r["source"]["layer"] == "-1" for r in power))
        self.assertTrue(all(r["source"]["name"] == "Валаам - Ляскеля" for r in power))
        self.assertFalse(
            any(r["type"] in ("CableSubmarine", "CableOverhead") for r in rows)
        )
        self.assertTrue(any(r["type"] == "osea:Ford" for r in rows))
        self.assertEqual(
            classify({"power": "cable", "seamark:type": "cable_submarine"}),
            ["CableSubmarine"],
        )

    def test_non_seamark_families(self):
        for tags, expected in [
            ({"historic": "wreck"}, "Wreck"),
            ({"location": "underwater", "power": "cable"}, "CableSubmarine"),
            ({"emergency": "marine_rescue"}, "RescueStation"),
            ({"shop": "chandlery"}, "SmallCraftFacility"),
            ({"natural": "wetland", "wetland": "tidalflat"}, "osea:IntertidalArea"),
            ({"man_made": "tower"}, "Landmark"),
            ({"natural": "cape"}, "LandRegion"),
            ({"seamark:buoy_lateral:category": "port"}, "LateralBuoy"),
        ]:
            self.assertIn(expected, classify(tags))

    def test_venice_canals(self):
        rows, _ = self.generate(
            [
                (
                    area((0.02, 0.02, 0.48, 0.22)),
                    {"water": "lagoon", "natural": "water", "name": "Laguna"},
                ),
                (
                    area((0.05, 0.05, 0.42, 0.2)),
                    {"place": "island", "name": "Giudecca"},
                ),
                (area((0.03, 0.1, 0.46, 0.12)), {"water": "canal", "natural": "water"}),
                (
                    area((0.14, 0.105, 0.16, 0.115)),
                    {"place": "islet", "name": "Piccola"},
                ),
                (area((0.06, 0.05, 0.08, 0.09)), {"leisure": "marina"}),
                (area((0.04, 0.05, 0.06, 0.08)), {"boundary": "marine_protected_area"}),
            ]
        )
        dry = unary_union(
            [geometry(r) for r in rows if r["type"] == "LandArea" and not r["origin"]]
        )
        self.assertTrue(dry.contains(Point(0.15, 0.11)))
        self.assertTrue(dry.contains(Point(0.07, 0.06)))
        self.assertFalse(dry.contains(Point(0.25, 0.11)))
        self.assertFalse(dry.contains(Point(0.04, 0.075)))
        island = [r for r in rows if r["id"] == "w2/LandArea"]
        self.assertEqual(len(island), 2)
        self.assertEqual(sum(r["owner"] for r in island), 1)
        self.assertGreater(island[0]["attributes"]["scaleMinimum"], 100000)

    def test_nested_water(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            p = objects(
                root,
                [
                    (area((i / 100, i / 100, 0.2 - i / 100, 0.2 - i / 100)), {})
                    for i in range(1, 5)
                ],
            )
            doc = ET.parse(p)
            r = ET.SubElement(doc.getroot(), "relation", id="10", version="1")
            for i in range(1, 5):
                ET.SubElement(
                    r,
                    "member",
                    type="way",
                    ref=str(i),
                    role="outer" if i % 2 else "inner",
                )
            for k, v in dict(
                type="multipolygon", natural="water", water="lake"
            ).items():
                ET.SubElement(r, "tag", k=k, v=v)
            doc.write(p)
            window(root, [p])
            (lake,) = dump(READER, root, "--features-only")
            shape = geometry(lake)
            self.assertEqual(
                [shape.contains(Point(i / 100 + 0.005, 0.1)) for i in range(1, 5)],
                [True, False, True, False],
            )

    def test_approach_across_boundary(self):
        rows, _ = self.generate(
            [
                (
                    [(0.251, 0.15)],
                    {"seamark:type": "buoy_lateral", "seamark:light:range": "18"},
                ),
                ([(0.249, 0.15)], {"seamark:type": "buoy_cardinal"}),
            ]
            + [
                ([(0.248 + i * 0.000001, 0.15)], {"man_made": "pier"})
                for i in range(45)
            ]
        )
        by = {r["id"]: r["attributes"]["scaleMinimum"] for r in rows if r["origin"]}
        self.assertGreaterEqual(by["n2/CardinalBuoy"], 45000)
        self.assertGreater(by["n1/LateralBuoy"], by["n2/CardinalBuoy"])
        self.assertEqual(len({v for k, v in by.items() if k.startswith("n1/")}), 1)
        self.assertTrue(
            all(
                v < 22000 for k, v in by.items() if k.endswith("/ShorelineConstruction")
            )
        )

    def test_waterfront_and_restrictions(self):
        rows, _ = self.generate(
            [
                (area((0.05, 0.01, 0.06, 0.02)), {"building": "yes", "maritime": tag})
                for tag in ("yes", "no")
            ]
            + [
                (
                    area(
                        (
                            0.11 + i * 0.02,
                            0.12497,
                            0.11 + i * 0.02 + size / 111320,
                            0.124995,
                        )
                    ),
                    {"building": "yes"},
                )
                for i, size in enumerate((4, 22, 90))
            ]
            + [
                (
                    area((0.25, 0.15, 0.26, 0.17)),
                    {
                        "leisure": "nature_reserve",
                        "anchoring": "no",
                        "anchoring:conditional": "yes @ (May)",
                        "fishing": "no",
                        "entry": "no",
                        "maxspeed:boat": "4 knots",
                    },
                ),
                (
                    [(0.3, 0.16)],
                    {"bridge": "yes", "bridge:movable": "no", "maxheight": "3"},
                ),
            ]
        )
        m = {r["id"]: r["attributes"] for r in rows if r["origin"]}
        self.assertIn("w1/osea:Nautical", m)
        self.assertNotIn("w2/Building", m)
        self.assertEqual(
            [m[f"w{i}/Building"]["scaleMinimum"] for i in (3, 4, 5)],
            [7999, 29999, 59999],
        )
        self.assertEqual(m["w6/RestrictedArea"]["restriction"], [3, 7, 27])
        self.assertEqual(m["w6/RestrictedArea"]["categoryOfRestrictedArea"], [4])
        self.assertIs(
            next(v["openingBridge"] for k, v in m.items() if k.endswith("/Bridge")),
            False,
        )
        self.assertFalse(any("SpanFixed" in k for k in m))

    def test_anchor(self):
        rows, _ = self.generate(
            [
                ([(0.2, 0.1), (0.25, 0.1), (0.22, 0.1399999)], {"waterway": "river"}),
                ([(-0.01, 0.1), (0.01, 0.1)], {"waterway": "river"}),
            ],
            view=(-0.25, 0, 0.5, 0.25),
        )
        (w1,) = [r for r in rows if r["id"] == "w1/River"]
        self.assertTrue(w1["owner"])
        self.assertEqual(w1["anchor"][0], 2499999)
        w2 = [r for r in rows if r["id"] == "w2/River"]
        self.assertEqual(len(w2), 2)
        self.assertEqual(sum(r["owner"] for r in w2), 1)
        self.assertEqual([r["anchor"][0] for r in w2], [0, 0])


if __name__ == "__main__":
    unittest.main()
