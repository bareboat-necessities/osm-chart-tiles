"""Progressive release tests on real encoded objects and an in-memory release."""

import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from coast import READER, pbf
from publication import Release
from coast_assemble import assemble
from coast_plan import pinned, regional, config
from distribution import validate, serial, sha, install
from rolling import reconcile, ready, SeamConflict
import coordinate
import native
import publish


class Rolling(unittest.TestCase):
    def test_dependencies(self):
        plan = pinned(config("coast-v1"), None)
        regional_plan = regional(plan)

        def cells(p):
            return sorted(
                (tuple(c), tuple(s)) for v in p["jobs"].values() for c, s in v["cells"]
            )

        self.assertEqual(cells(plan), cells(regional_plan))
        self.assertTrue(
            all(len(v["cells"]) <= 72 for v in regional_plan["jobs"].values())
        )
        self.assertEqual(ready(regional_plan, ["pbf-malta"], set(), 16), ["malta-000"])
        self.assertFalse(ready(regional_plan, ["retry-1-malta"], set(), 16))
        self.assertFalse(ready(regional_plan, ["pbf-malta"], {"malta-000"}, 16))
        self.assertEqual(
            len(ready(regional_plan, ["pbf-" + k for k in plan["sources"]], set(), 16)),
            16,
        )
        self.assertFalse(
            any("+" in k for k in ready(regional_plan, ["pbf-england"], set(), 16))
        )

    def test_producer(self):
        with patch.object(
            coordinate,
            "api",
            return_value=dict(
                head_branch="main",
                event="pull_request",
                path=".github/workflows/coast.yml",
                head_repository={"full_name": publish.REPO},
            ),
        ):
            with self.assertRaisesRegex(ValueError, "untrusted"):
                coordinate.producer(42)

    def test_active_matrix(self):
        meta = dict(
            id=42,
            head_branch="main",
            event="push",
            status="queued",
            path=".github/workflows/coast.yml",
            head_repository={"full_name": publish.REPO},
        )
        with patch.object(
            coordinate,
            "api",
            side_effect=[
                {
                    "workflow_runs": [
                        dict(meta, id=44, status="completed"),
                        dict(meta, id=43, event="pull_request"),
                        meta,
                    ]
                },
                meta,
            ],
        ):
            self.assertEqual(coordinate.producer(0), 42)

    def test_plan_startup(self):
        with patch.object(coordinate.time, "sleep") as wait, patch.object(
            coordinate, "artifacts", side_effect=[{}, {"plan": 123}, {}]
        ), patch.object(
            coordinate,
            "api",
            side_effect=[
                {"status": "in_progress"},
                {"status": "completed", "conclusion": "failure"},
            ],
        ):
            self.assertEqual(coordinate.await_plan(42), {"plan": 123})
            wait.assert_called_once_with(30)
            with self.assertRaisesRegex(RuntimeError, "ended without a plan"):
                coordinate.await_plan(43)

    def test_recovery(self):
        source = {"retry-1-a": {}, "pbf-b": {}, "retry-1-b": {}}
        repair = coordinate.Recovery(42)
        with patch.dict(
            os.environ, GITHUB_RUN_ID="43", GITHUB_SHA="test"
        ), patch.object(
            coordinate, "dispatch", side_effect=[50, 51, 52]
        ) as dispatch, patch.object(
            coordinate,
            "artifacts",
            side_effect=[
                {"retry-2-a": {}},
                {"pbf-a": {"digest": "sha256:abc", "id": 27}},
            ],
        ):
            repair.follow(source, ["a", "b"])
            self.assertEqual(repair.active, {50: {"a"}})
            repair.follow(source, ["a", "b"])
            self.assertEqual(repair.active, {51: {"a"}})
            repair.follow(source, ["a", "b"])
            self.assertFalse(repair.active)
            self.assertEqual(source["pbf-a"]["id"], 27)
            self.assertEqual(
                coordinate.launch(
                    42, {"jobs": {"ab": {"inputs": ["a", "b"]}}}, ["ab"], repair.files
                ),
                52,
            )
            worker = json.loads(dispatch.call_args.args[1]["workers"])[0]
            self.assertEqual(worker["pattern"], "pbf-@(b)")
            self.assertEqual(json.loads(worker["recovered"]), [source["pbf-a"]])
            coordinate.Recovery(43).follow({"retry-1-a": {}}, ["a"])
            self.assertEqual(dispatch.call_count, 3)

    def test_coordinator_recovery(self):
        c = {"generation": "verified"}
        with patch.object(coordinate, "api", return_value={"id": 1}), patch.object(
            publish, "inventory", return_value={}
        ), patch.object(
            publish, "baseline", return_value=("previous.json", c)
        ), patch.object(
            coordinate.Release, "write"
        ) as write, patch.object(
            coordinate.Release, "fetch", return_value=serial(c)
        ):
            self.assertEqual(coordinate.Release().entry, "catalog.json")
            write.assert_called_once()

        calls = []

        def activate(plan, reader, release, inbox, keys, done):
            calls.append(keys)
            if "c" in keys:
                raise SeamConflict("coast-c", "coast-d", (0, 0))

        waiting = {"a", "b", "c"}
        with patch.object(coordinate, "activate", activate):
            coordinate.drain(None, None, None, None, waiting, set(), set())
        self.assertEqual(calls[-1], {"a", "b"})
        self.assertEqual(waiting, {"c"})

        with tempfile.TemporaryDirectory() as d:

            def unpack(item, dest):
                if item == "b":
                    raise ValueError("bad digest")
                (dest / "worker-a.json").write_text("{}")

            active = {1: {"a", "b"}}
            waiting, failed = set(), set()
            with patch.object(
                coordinate, "artifacts", return_value={"chart-a": "a", "chart-b": "b"}
            ), patch.object(coordinate, "unpack", unpack):
                coordinate.collect(active, Path(d), waiting, failed, False)
            self.assertEqual(waiting, {"a"})
            self.assertEqual(failed, {"b"})
            self.assertFalse(active)

    def test_retire_only_unreferenced_hashes(self):
        remote = Release()
        old = sha(b"old") + ".catalog.json"
        reused = sha(b"reference") + ".pack"
        stale = sha(b"retired") + ".pack"
        remote.files = {
            old: b"old",
            reused: b"reference",
            stale: b"retired",
            "catalog.json": b"catalog",
            "notes.txt": b"notes",
        }
        self.assertEqual(coordinate.retired(remote.inventory(), {reused}), [old, stale])
        remote.files[old] = b"tampered"
        with self.assertRaisesRegex(ValueError, "unverified"):
            coordinate.retired(remote.inventory(), {reused})

    def test_live(self):
        with tempfile.TemporaryDirectory() as d:
            base = Path(d)
            jobs = {
                k: dict(inputs=["a"], cells=[[[i, 0], ["a"]]])
                for i, k in enumerate(["left", "right"])
            }
            plan = dict(
                policy={"contextDegrees": 0.06},
                sources={"a": "source-one"},
                jobs=jobs,
                indexSha256="0" * 64,
                pilot=None,
            )
            path = base / "a.osm.pbf"
            pbf(path, 1)
            src = base / "input"
            work = base / "out"
            native.extract(plan, "a", path, src)
            for k in jobs:
                native.build(plan, k, base, src, work, READER)
            remote = Release()
            with patch.object(publish, "gh", remote.gh), patch.object(
                publish, "inventory", remote.inventory
            ), patch.object(publish, "download", remote.files.__getitem__), patch.dict(
                os.environ, GITHUB_STEP_SUMMARY=""
            ):

                def stage(n, keys):
                    root = base / n
                    c = assemble(plan, work, root, jobs=keys)
                    with self.assertRaisesRegex(ValueError, "incomplete coverage"):
                        publish.publish(root)
                    entry, prior = publish.baseline(remote.inventory())
                    result, changed = reconcile(
                        plan, prior, c, root, READER, remote.files.__getitem__
                    )
                    return publish.promote(
                        root, result, changed, remote.inventory(), entry, prior
                    )

                first = stage("one", ["left"])
                a = json.loads(remote.files["catalog.json"])
                self.assertEqual(first["changedTiles"], 1)
                self.assertEqual(len(a["tiles"]), 1)
                # A migration can append source ordinals and change the
                # translator's accounting without changing the source PBF.
                from copy import deepcopy

                before = deepcopy(a)
                before["mapping"] = 2
                before["scamin"] = 4
                before["sources"]["coast-left"]["planSha256"] = "0" * 64
                before["sourceInventory"]["a"]["counts"] = {"legacy": 1}
                trial = base / "migration"
                batch = assemble(plan, work, trial, jobs=["right"])
                batch["sourceOrder"].append("z")
                # Re-sign the locally assembled artifact with an extended order.
                batch.pop("generation")
                batch["generation"] = sha(serial(batch))
                merged, _ = reconcile(
                    plan, before, batch, trial, READER, remote.files.__getitem__
                )
                self.assertEqual(merged["sources"]["coast-left"]["mapping"], 2)
                self.assertEqual(merged["sources"]["coast-left"]["scamin"], 4)
                self.assertEqual(merged["mapping"], 3)
                self.assertEqual(a["progress"]["pending"], ["coast-right", "offshore"])
                original = remote.files.copy()
                file = work / "worker-right.json"
                worker = json.loads(file.read_bytes())
                old = file.read_bytes()
                for row in worker["edges"]:
                    if row[1][0] == row[2][0] == 2500000:
                        row[-1] = "9" * 64
                file.write_bytes(serial(worker))
                with self.assertRaises(SeamConflict):
                    stage("seam", ["right"])
                file.write_bytes(old)
                worker = json.loads(old)
                worker["sources"]["a"]["sha256"] = "1" * 64
                file.write_bytes(serial(worker))
                with self.assertRaisesRegex(ValueError, "inconsistent"):
                    stage("tampered", ["right"])
                file.write_bytes(old)
                self.assertEqual(original, remote.files)
                second = stage("two", ["right"])
                b = json.loads(remote.files["catalog.json"])
                self.assertEqual(
                    remote.files["previous.json"], original["catalog.json"]
                )
                self.assertEqual(second["uploads"][-1], "catalog.json")
                self.assertEqual(
                    [second["changedTiles"], second["reusedTiles"]], [1, 1]
                )
                self.assertEqual(a["tiles"][0], b["tiles"][0])
                self.assertEqual(len(b["tiles"]), 2)
                self.assertEqual(stage("three", ["right"])["uploads"], [])
                remote.files["catalog.json"] = b"{"
                self.assertEqual(
                    stage("recover", ["right"])["uploads"], ["catalog.json"]
                )

                def download(item, target):
                    target.write_bytes(remote.files[item["url"].split("/")[-1]])

                validate(base / "client", install(base / "client", download), READER)
                # A new edition can change a region while neighbours keep their provenance.
                plan["sources"]["a"] = "source-two"
                for k in jobs:
                    file = work / ("worker-" + k + ".json")
                    w = json.loads(file.read_bytes())
                    w["plan"] = sha(serial(plan))
                    w["sources"]["a"].update(
                        url="source-two", date="2026-02-01T00:00:00Z"
                    )
                    file.write_bytes(serial(w))
                self.assertEqual(stage("no-op", ["left"])["uploads"], [])


if __name__ == "__main__":
    unittest.main()
