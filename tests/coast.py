"""Two overlapping extracts, two independent jobs, one stable coastal catalog."""

import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import osmium
import shapely as s
import coast_assemble, coast_build, coast_extract, coast_plan
from audit import audit
from distribution import serial, validate
from incremental import content
from publish import publish

READER = Path(sys.argv.pop(1))


class Geography:
    def __init__(self, cache):
        pass

    def compose(self, window, waters, islands, frame):
        land = s.box(-1, -1, 1, 0.125)
        return [(land, window.difference(land))] * 5


def pbf(path, v, *, moved=False, removed=False):
    header = osmium.io.Header()
    header.set("osmosis_replication_timestamp", "2026-01-01T00:00:00Z")
    with osmium.SimpleWriter(str(path), header=header) as writer:
        xs = [0.06, 0.07, 0.08] if moved else [0.23, 0.25, 0.27]
        for i, x in enumerate(xs, start=1):
            tags = {"waterway": "fuel", "name": f"Fuel {v}"} if i == 2 else {}
            if removed:
                tags = {"name": "former fuel dock"} if i == 2 else {}
            writer.add_node(
                osmium.osm.mutable.Node(id=i, version=v, location=(x, 0.15), tags=tags)
            )
        writer.add_way(
            osmium.osm.mutable.Way(
                id=10,
                version=v,
                nodes=[1, 2, 3],
                tags={} if removed else {"waterway": "fairway"},
            )
        )
        writer.add_relation(
            osmium.osm.mutable.Relation(
                id=20,
                version=v,
                members=[("w", 10, "")],
                tags={} if removed else {"route": "ferry", "type": "route"},
            )
        )


class Coast(unittest.TestCase):
    def test_light_rank_across_cell_edge(self):
        from generate import prepare

        for tags in (
            {"seamark:type": "light_minor"},
            {"man_made": "lighthouse", "seamark:light:character": "Fl"},
            {"seamark:type": "buoy_lateral", "seamark:light:character": "Fl"},
        ):
            with self.subTest(tags=tags):
                db = coast_build.Located([])
                db.items["n1"] = (tags, [1, 0, "", []], s.Point(0.251, 0.15).wkb)
                db.items["n2"] = (
                    {"seamark:type": "buoy_cardinal"},
                    [1, 0, "", []],
                    s.Point(0.249, 0.15).wkb,
                )
                # Busy shoreline reduces the ordinary scale below the
                # approach floors. Only the competing light affects rank.
                for i in range(24):
                    db.items[f"n{10+i}"] = (
                        {"man_made": "pier"},
                        [1, 0, "", []],
                        s.Point(0.248, 0.15).wkb,
                    )
                for east in (0.25, 0.5):
                    _, _, records, _ = prepare(
                        db, Geography(None), (0, 0, east, 0.25), 50, 0.25, context=0.06
                    )
                    self.assertEqual(
                        any(r["osm"] == "n1" for r in records), east == 0.5
                    )
                    buoy = next(r for r in records if r["osm"] == "n2")
                    self.assertEqual(buoy["scale"], 59999)

    def test_shoreline_along_frame(self):
        from audit import audit_tiles
        from codec import blocks, pack_tile

        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            west = s.box(-1, -1, 0.25, 1)

            def verify(east):
                tiles = []
                for i, land in enumerate((west, east)):
                    b = (i / 4, 0, (i + 1) / 4, 0.25)
                    levels = [(land, s.box(*b).difference(land))] * 5
                    raw = pack_tile(b, blocks(b, levels, [], False), 1)
                    (root / str(i)).write_bytes(raw)
                    tiles.append(dict(pack=str(i), offset=0, length=len(raw)))
                return audit_tiles(root, dict(tiles=tiles, generation="test"), {})

            self.assertEqual(verify(west)["counts"]["sharedEdges"], 5)
            # Reject a missing real edge or two land sides claiming one.
            for east in (s.box(-1, -1, 0.24, 1), s.box(0.25, -1, 1, 1)):
                with self.assertRaisesRegex(ValueError, "surface seam"):
                    verify(east)

    def test_superseded_before_routing(self):
        plan = dict(
            policy=dict(contextDegrees=0.06),
            sources={"a": "old", "b": "new"},
            jobs={
                "0": dict(
                    inputs=["a", "b"],
                    cells=[[[0, 0], ["a", "b"]], [[1, 0], ["a", "b"]]],
                )
            },
        )
        for removed in (False, True):
            with self.subTest(removed=removed), tempfile.TemporaryDirectory() as tmp:
                src = Path(tmp)
                for v, k in enumerate("ab", 1):
                    path = src / (k + ".osm.pbf")
                    pbf(
                        path,
                        v,
                        removed=removed and v == 2,
                        moved=not removed and v == 2,
                    )
                    coast_extract.extract(plan, k, path, src)
                for x in (0, 1):
                    paths = [src / coast_extract.filename((x, 0), k) for k in "ab"]
                    store = coast_build.Located(
                        [p for p in paths if p.exists()], list(src.glob("*.versions"))
                    )
                    self.assertEqual(
                        set(store.items),
                        set() if x or removed else {"n2", "w10", "r20"},
                    )
                    self.assertTrue(all(o[1][0] == 2 for o in store.items.values()))

    def test_nested_dock(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp)
            path = src / "nested.osm.pbf"
            header = osmium.io.Header()
            header.set("osmosis_replication_timestamp", "2026-01-01T00:00:00Z")
            with osmium.SimpleWriter(str(path), header=header) as writer:
                for i, point in enumerate(
                    [
                        (0.02, 0.02),
                        (0.22, 0.02),
                        (0.22, 0.22),
                        (0.02, 0.22),
                        (0.07, 0.07),
                        (0.1, 0.07),
                        (0.1, 0.1),
                        (0.07, 0.1),
                    ],
                    1,
                ):
                    writer.add_node(
                        osmium.osm.mutable.Node(id=i, version=1, location=point)
                    )
                for ident, refs in [(11, [1, 2, 3, 4, 1]), (12, [5, 6, 7, 8, 5])]:
                    writer.add_way(
                        osmium.osm.mutable.Way(id=ident, version=1, nodes=refs)
                    )
                writer.add_relation(
                    osmium.osm.mutable.Relation(
                        id=20,
                        version=1,
                        members=[("w", 11, "outer"), ("w", 12, "inner")],
                        tags={"type": "multipolygon"},
                    )
                )
                writer.add_relation(
                    osmium.osm.mutable.Relation(
                        id=21,
                        version=1,
                        members=[("r", 20, "outer")],
                        tags={"type": "multipolygon", "waterway": "dock"},
                    )
                )
            plan = dict(
                policy=dict(contextDegrees=0.06),
                sources={"a": "test"},
                jobs={"0": dict(inputs=["a"], cells=[[[0, 0], ["a"]]])},
            )
            coast_extract.extract(plan, "a", path, src)
            db = coast_build.Located(list(src.glob("*.zst")))
            self.assertEqual(set(db.items), {"r21"})
            self.assertFalse(db.geometry("r21").covers(s.Point(0.08, 0.08)))

    def test_maritime_no_requires_proximity(self):
        from generate import prepare

        db = coast_build.Located([])
        for i, tag in enumerate(["yes", "no"], 1):
            db.items["w" + str(i)] = (
                {"building": "yes", "maritime": tag},
                [1, 0, "", []],
                s.box(0.05, 0.01, 0.06, 0.02).wkb,
            )
        grid, levels, records, report = prepare(
            db, Geography(None), (0, 0, 0.25, 0.25), 50, 0.25, context=0.06
        )
        self.assertEqual([row["osm"] for row in records], ["w1"])
        self.assertEqual(report["rejections"]["outside-building-band"], 1)

    def test_incomplete_refresh_leaves_grid_untouched(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            grid = base / "grid.json"
            grid.write_text("existing")
            with patch.object(coast_plan, "basemap"), patch.object(
                coast_plan, "refresh", return_value={"jobs": {}}
            ):
                with self.assertRaisesRegex(ValueError, "would lose previous coverage"):
                    coast_plan.main(base, base / "plan.json", None, grid)
            self.assertEqual(grid.read_text(), "existing")

    def test_repaired_surface_clip(self):
        from spatial import window_cut

        # An OSMSHP polygon with a collapsed spike has both line and area parts.
        g = s.make_valid(s.Polygon([(0, 0), (2, 0), (2, 1), (3, 1), (2, 1), (0, 1)]))
        self.assertEqual(g.geom_type, "GeometryCollection")
        window = s.box(0.5, -1, 2.5, 2)
        for frame in (None, s.box(1, 0, 2, 1).boundary):
            self.assertTrue(window_cut(g, window, frame).equals(s.box(0.5, 0, 2, 1)))

    def test_europe(self):
        policy = coast_plan.config("coast-v1")
        plan = coast_plan.pinned(policy, None)
        all_cells = [
            cell for job in plan["jobs"].values() for cell, keys in job["cells"]
        ]
        self.assertEqual(len(all_cells), len(set(all_cells)))
        self.assertEqual(len(all_cells), 6565)
        self.assertEqual(len(plan["sources"]), 76)
        self.assertLessEqual(len(plan["jobs"]), policy["workers"])
        # Atlantic, Baltic, Channel, Mediterranean, Black Sea and Arctic.
        for lon, lat in [
            (-9.14, 38.7),
            (24.96, 60.15),
            (1.31, 51.12),
            (12.34, 45.43),
            (30.74, 46.48),
            (15.64, 78.22),
        ]:
            import math

            self.assertIn((math.floor(lon * 4), math.floor(lat * 4)), set(all_cells))
        self.assertNotIn((9, 195), all_cells)

    def test_many_destinations(self):
        import cbor2

        with tempfile.TemporaryDirectory() as tmp:
            first, second = Path(tmp) / "first", Path(tmp) / "second"
            outputs = coast_extract.Streams(limit=1)
            for i, dest in enumerate([first, second, first]):
                outputs.write(
                    dest, cbor2.dumps([f"n{i}", {}, [1, 0, "", []], s.Point(i, 0).wkb])
                )
            outputs.close()
            db = coast_build.Located([first, second])
            self.assertEqual(list(db.items), ["n0", "n2", "n1"])

    def test_shards(self):
        policy = dict(
            sourceGroups={"coast": ["a", "b"]}, contextDegrees=0.06, workers=2
        )
        idx = dict(
            features=[
                dict(
                    properties=dict(
                        id=k,
                        urls=dict(
                            pbf="https://download.geofabrik.de/" + k + "-latest.osm.pbf"
                        ),
                    ),
                    geometry=s.geometry.mapping(s.box(-1, -1, 1, 1)),
                )
                for k in "ab"
            ]
        )
        with self.assertRaisesRegex(ValueError, "missing extracts"):
            coast_plan.plan([(0, 0)], policy, dict(features=idx["features"][:1]))
        plan = coast_plan.plan([(0, 0), (1, 0), (0, 0)], policy, idx)
        plan.update(pilot="a", indexSha256="1" * 64)
        self.assertEqual(len(plan["jobs"]), 2)
        with tempfile.TemporaryDirectory() as tmp, patch.object(
            coast_build, "Geography", Geography
        ):
            root = Path(tmp)
            src = root / "input"
            out = root / "out"
            product = root / "product"
            for rev, k in enumerate("ab", 1):
                path = root / (k + ".osm.pbf")
                pbf(path, rev)
                coast_extract.extract(plan, k, path, src)
            for j in ("0", "1"):
                if j == "1":
                    with self.assertRaises(FileNotFoundError):
                        coast_assemble.assemble(plan, out, product)
                coast_build.build(plan, j, root, src, out, READER)
            c = coast_assemble.assemble(plan, out, product)
            self.assertEqual([t["features"] for t in c["tiles"]], [2, 3])
            validate(product, c, READER)
            counts = audit(product)["counts"]
            self.assertEqual(counts["sharedEdges"], 5)
            self.assertEqual(counts["logicalFeatures"], 3)
            self.assertEqual(counts["anchors"], 3)
            self.assertEqual(
                content(c),
                content(dict(c, sourceInventory={}, extractIndexSha256="changed")),
            )
            with self.assertRaisesRegex(ValueError, "incomplete coverage"):
                publish(product)
            import subprocess

            rows = [
                json.loads(s)
                for s in subprocess.check_output(
                    [READER, product / "catalog.json", "--dump", "--features-only"]
                ).splitlines()
            ]
            self.assertTrue(all(row["origin"][0] == 2 for row in rows))
            self.assertEqual(
                sum(row["source"].get("name") == "Fuel 2" for row in rows), 1
            )
            file = out / "worker-1.json"
            worker = json.loads(file.read_bytes())
            original = file.read_bytes()
            worker["edges"][0][-1] = "0" * 64
            file.write_bytes(serial(worker))
            with self.assertRaisesRegex(ValueError, "surface seam"):
                coast_assemble.assemble(plan, out, product)
            worker = json.loads(original)
            worker["sources"]["b"]["sha256"] = "2" * 64
            file.write_bytes(serial(worker))
            with self.assertRaisesRegex(ValueError, "source revisions"):
                coast_assemble.assemble(plan, out, product)
            file.write_bytes(original)
            next(src.glob("*.zst")).write_bytes(b"broken")
            with self.assertRaisesRegex(ValueError, "changed routed"):
                for j in plan["jobs"]:
                    coast_build.build(plan, j, root, src, out, READER)


if __name__ == "__main__":
    unittest.main()
