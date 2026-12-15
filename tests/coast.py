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
import coast_assemble, coast_plan, native
from audit import audit
from distribution import serial, validate
from incremental import content
from publish import publish

READER = Path(sys.argv.pop(1))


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
                    native.extract(plan, k, path, src)
                out = src / "out"
                native.build(plan, "0", src, src, out, READER)
                rows = native.dump(READER, out, "--features-only")
                self.assertEqual(
                    {r["id"].split("/")[0] for r in rows},
                    set() if removed else {"n2", "w10", "r20"},
                )
                self.assertTrue(
                    all(r["origin"][0] == 2 and r["anchor"][0] < 2000000 for r in rows)
                )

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
            native.extract(plan, "a", path, src)
            native.build(plan, "0", src, src, src / "out", READER)
            (row,) = native.dump(READER, src / "out", "--features-only")
            self.assertEqual(row["id"], "r21/DockArea")
            self.assertEqual([p[0] for p in row["paths"]], [2, 3])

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

    def test_europe(self):
        policy = coast_plan.config("coast-v1")
        plan = coast_plan.pinned(policy, None)
        all_cells = [
            cell for job in plan["jobs"].values() for cell, keys in job["cells"]
        ]
        self.assertEqual(len(all_cells), len(set(all_cells)))
        self.assertEqual(len(all_cells), 10478)
        self.assertEqual(len(plan["sources"]), 133)
        self.assertLessEqual(len(plan["jobs"]), policy["workers"])
        # Atlantic, Baltic, Channel, Mediterranean, Black Sea and Arctic.
        for lon, lat in [
            (30.36, 59.93),
            (31.6, 60.75),
            (28.18, 59.3),
            (35.4, 61.7),
            (37.62, 55.75),
            (49.1, 55.79),
            (19.05, 47.50),
            (6.96, 50.94),
            (-9.14, 38.7),
            (24.96, 60.15),
            (1.31, 51.12),
            (12.34, 45.43),
            (30.74, 46.48),
            (15.64, 78.22),
        ]:
            import math

            self.assertIn((math.floor(lon * 4), math.floor(lat * 4)), set(all_cells))
        self.assertNotIn((9, 140), all_cells)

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
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            src = root / "input"
            out = root / "out"
            product = root / "product"
            for rev, k in enumerate("ab", 1):
                path = root / (k + ".osm.pbf")
                pbf(path, rev)
                native.extract(plan, k, path, src)
            for j in ("0", "1"):
                if j == "1":
                    with self.assertRaises(FileNotFoundError):
                        coast_assemble.assemble(plan, out, product)
                native.build(plan, j, root, src, out, READER)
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
            with self.assertRaisesRegex(ValueError, "corrupt routed bin"):
                for j in plan["jobs"]:
                    native.build(plan, j, root, src, out, READER)


if __name__ == "__main__":
    unittest.main()
