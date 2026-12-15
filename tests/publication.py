"""Exercise real encoded tiles and a release inventory without network or writes to GitHub."""

import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import native
from distribution import BASE, put, serial, sha, validate, install
from spatial import tile_id
import publish


class Release:
    def __init__(self):
        self.files = {}
        self.attempts = []
        self.failed = None

    def inventory(self):
        return {
            name: dict(
                id=i,
                state="starter" if raw is None else "uploaded",
                digest="sha256:" + sha(raw or b""),
                size=len(raw or b""),
            )
            for i, (name, raw) in enumerate(self.files.copy().items())
        }

    def gh(self, *args):
        if args[:2] == ("release", "list"):
            return serial([{"tagName": publish.TAG}])
        if args[:3] == ("api", "--method", "DELETE"):
            key = list(self.files)[int(args[3].split("/")[-1])]
            assert self.files[key] is None
            del self.files[key]
            return b""
        assert args[:3] == ("release", "upload", publish.TAG)
        f = Path(args[3])
        assert (f.name in self.files) == ("--clobber" in args)
        self.attempts.append(f.name)
        if self.failed == f.name:
            self.failed = None
            self.files[f.name] = None
            raise subprocess.CalledProcessError(1, ["gh"])
        self.files[f.name] = f.read_bytes()
        return b""


def build(root, variant, run):
    root.mkdir(exist_ok=True)
    data = bytearray()
    tiles = []
    with tempfile.TemporaryDirectory() as tmp:
        cache = Path(tmp)
        src = native.objects(
            cache,
            [
                (
                    [(4 + i / 4 + 0.125, 52.125)],
                    {"waterway": "fuel"} if i in variant else {},
                )
                for i in range(3)
            ],
        )
        native.window(cache, [src], (4, 52, 4.75, 52.25))
        raw_tiles = [p.read_bytes() for p in sorted(cache.glob("*.osea"))]
    for i in range(3):
        b = [4 + i / 4, 52, 4 + (i + 1) / 4, 52.25]
        raw = raw_tiles[i]
        tiles.append(
            dict(
                id=tile_id(b) + ".osea",
                bounds=b,
                display=b,
                offset=len(data),
                length=len(raw),
                sha256=sha(raw),
                region="port",
            )
        )
        data.extend(raw)
    name = sha(data) + ".pack"
    put(root, name, data)
    for tile in tiles:
        tile.update(pack=name, url=BASE + name)
    assets = {name: dict(url=BASE + name, bytes=len(data), sha256=sha(data))}
    for payload, ext in [
        (b"constant", "preview.png"),
        (str(run).encode(), "measurements.json"),
    ]:
        key = sha(payload) + "." + ext
        put(root, key, payload)
        assets[key] = dict(url=BASE + key, bytes=len(payload), sha256=sha(payload))
    c = dict(
        format=1,
        schema=1,
        extensions=1,
        grid=0.25,
        tiles=tiles,
        assets=assets,
        sources={"port": {"date": run}},
        availability={"port": "empty-nautical"},
        generatorRevision=str(run),
    )
    c["generation"] = sha(serial(c))
    raw = serial(c)
    put(root, sha(raw) + ".catalog.json", raw)
    put(root, "catalog.json", raw)
    return c


def test(root, cli):
    remote = Release()
    directory = root / "new"
    with patch.object(publish, "gh", remote.gh), patch.object(
        publish, "inventory", remote.inventory
    ), patch.object(publish, "download", remote.files.__getitem__), patch.object(
        publish.time, "sleep"
    ), patch.dict(
        os.environ, GITHUB_STEP_SUMMARY=""
    ):
        incomplete = build(directory, set(), 0)
        incomplete["availability"]["other"] = "unbuilt"
        del incomplete["generation"]
        incomplete["generation"] = sha(serial(incomplete))
        put(directory, "catalog.json", serial(incomplete))
        try:
            publish.publish(directory, cli)
        except ValueError as exc:
            assert "incomplete coverage" in str(exc)
        else:
            raise AssertionError("partial release accepted")
        assert not remote.attempts
        a = build(directory, set(), 1)
        publish.publish(directory, cli)
        original = remote.files.copy()
        remote.attempts.clear()
        build(directory, set(), 2)
        assert publish.publish(directory, cli)["unchanged"]
        assert not remote.attempts and original == remote.files
        # Change only the middle tile. Simulate a failed immutable upload.
        b = build(directory, {1}, 3)
        new = b["tiles"][1]["sha256"] + ".pack"
        remote.failed = new
        result = publish.publish(directory, cli)
        cat = json.loads(remote.files["catalog.json"])
        pack = a["tiles"][0]["pack"]
        assert result["changedTiles"] == 1 and result["reusedTiles"] == 2
        assert result["uploads"][-2:] == ["previous.json", "catalog.json"]
        assert not any(n.endswith("preview.png") for n in result["uploads"])
        assert [n for n in result["uploads"] if n.endswith(".pack")] == [new]
        assert len(remote.files[new]) == b["tiles"][1]["length"]
        assert remote.files["previous.json"] == original["catalog.json"]
        assert cat["assets"][pack]["unused"] == [
            [a["tiles"][1]["offset"], a["tiles"][1]["length"]]
        ]
        for i in (0, 2):
            assert cat["tiles"][i] == a["tiles"][i]

        def fetch(item, path):
            path.write_bytes(remote.files[item["url"].split("/")[-1]])

        install(root / "download", fetch)
        validate(root / "download", cat, cli)
        bad = json.loads(serial(cat))
        del bad["assets"][pack]["unused"]
        bad.pop("generation")
        bad["generation"] = sha(serial(bad))
        put(root / "download", "catalog.json", serial(bad))
        try:
            validate(root / "download", bad)
        except ValueError:
            pass
        else:
            raise AssertionError("undeclared pack hole")
        assert (
            subprocess.run(
                [cli, root / "download/catalog.json", "--verify"], capture_output=True
            ).returncode
            != 0
        )
        remote.attempts.clear()
        build(directory, {1}, 4)
        assert publish.publish(directory, cli)["uploads"] == [] and not remote.attempts
        # Old pack now has an unused prefix spanning two superseded tiles.
        build(directory, {0, 1}, 5)
        assert publish.publish(directory, cli)["changedTiles"] == 1
        next_catalog = json.loads(remote.files["catalog.json"])
        assert next_catalog["assets"][pack]["unused"] == [[0, a["tiles"][2]["offset"]]]
        # Simulate interrupted catalog replacement and verify pointer-only repair.
        for damaged in (None, b"{"):
            remote.files["catalog.json"] = damaged
            build(directory, {1}, 6)
            assert publish.publish(directory, cli)["uploads"] == ["catalog.json"]
            assert (
                remote.files["catalog.json"]
                == remote.files["previous.json"]
                == serial(cat)
            )


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        test(Path(tmp), sys.argv[1])
