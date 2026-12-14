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


def pbf(path, v):
    header = osmium.io.Header()
    header.set("osmosis_replication_timestamp", "2026-01-01T00:00:00Z")
    with osmium.SimpleWriter(str(path), header=header) as writer:
        for i, x in enumerate([0.23, 0.25, 0.27], start=1):
            tags = {"waterway": "fuel", "name": f"Fuel {v}"} if i == 2 else {}
            writer.add_node(
                osmium.osm.mutable.Node(id=i, version=v, location=(x, 0.15), tags=tags)
            )
        writer.add_way(
            osmium.osm.mutable.Way(
                id=10, version=v, nodes=[1, 2, 3], tags={"waterway": "fairway"}
            )
        )
        writer.add_relation(
            osmium.osm.mutable.Relation(
                id=20,
                version=v,
                members=[("w", 10, "")],
                tags={"route": "ferry", "type": "route"},
            )
        )


class Coast(unittest.TestCase):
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
