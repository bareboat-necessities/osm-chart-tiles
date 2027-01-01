# Copyright (c) 2026 Mikhail Grushinskiy
"""The private extract cache must never change what a build reads."""
import datetime
import hashlib
import importlib.util
import json
import os
import re
import tempfile
import threading
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from unittest.mock import patch

spec = importlib.util.spec_from_file_location("extract_cache", "tools/extract-cache.py")
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)
manifests, blobs, leaks, broken, refused = {}, {}, [], [], []


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    def reply(self, code, body=b"", **headers):
        self.send_response(code)
        for key, value in headers.items():
            self.send_header(key, value)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        authorization, name = self.headers.get("Authorization"), self.path.split("/")[-1]
        if self.path.startswith("/storage/"):
            if authorization:
                leaks.append(self.path)
            return self.reply(200, blobs[name])
        if self.path.startswith("/token"):
            return self.reply(200, json.dumps({"token": "write" if "push" in self.path else "read"}).encode())
        if authorization not in ("Bearer read", "Bearer write"):
            return self.reply(401)
        if broken:
            return self.reply(broken.pop())
        if "/tags/list" in self.path:
            query = urllib.parse.parse_qs(urllib.parse.urlsplit(self.path).query)
            after = query.get("last", [""])[0]
            page = [t for t in sorted(manifests) if t > after][:3]
            return self.reply(200, json.dumps({"tags": page or None}).encode())
        if "/manifests/" in self.path:
            return self.reply(200, manifests[name]) if name in manifests else self.reply(404)
        self.reply(307, Location="/storage/"+name)

    def body(self):
        return self.rfile.read(int(self.headers.get("Content-Length", 0)))

    def do_POST(self):
        self.body()
        self.reply(202 if self.headers.get("Authorization") == "Bearer write" else 401, Location="/upload/1?state=x")

    def do_PUT(self):
        data, digest = self.body(), "sha256:"
        if self.headers.get("Authorization") != "Bearer write":
            return self.reply(401)
        if "/manifests/" in self.path:
            manifests[self.path.split("/")[-1]] = data
            return self.reply(201)
        if refused:
            return self.reply(refused.pop())
        digest += hashlib.sha256(data).hexdigest()
        if not self.path.endswith("digest=sha256%3A"+digest[7:]) or "state=x" not in self.path:
            return self.reply(400)
        blobs[digest] = data
        self.reply(201)


server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
threading.Thread(target=server.serve_forever, daemon=True).start()
tool.registry.REGISTRY = f"http://127.0.0.1:{server.server_port}"
os.environ.update(OSM_CACHE_TOKEN="secret", GITHUB_ACTOR="actor")
url = "https://download.geofabrik.de/europe/{}-{}.osm.pbf"
pinned = "https://github.com/bareboat-necessities/osm-chart-tiles/releases/download/x/planet-261217.osm.pbf"


def planned(day, *keys):
    return {"sources": {**{k: url.format(k, day) for k in keys}, "planet-maritime": pinned}, "jobs": {}}


with tempfile.TemporaryDirectory() as d, patch("time.sleep"):
    plan, target, asked, refusing = Path(d)/"plan.json", Path(d)/"region.osm.pbf", [], set()

    def original(path, key, file):
        asked.append(key)
        if key in refusing:
            return 1
        file.write_bytes(b"original "+key.encode())
        return 0

    keys = ["malta", "isle-of-man", "albania", "cyprus"]
    plan.write_text(json.dumps(planned("261223", *keys)))
    parsed = json.loads(plan.read_text())
    assert tool.cacheable(parsed) == dict.fromkeys(keys, "261223")
    assert tool.missing(parsed) == sorted(keys)
    dealt = [g["extracts"].split(",") for g in tool.groups([str(i) for i in range(21)])]
    assert sorted(sum(dealt, [])) == sorted(map(str, range(21))) and max(map(len, dealt)) == tool.GROUP
    assert tool.groups(["malta"]) == [{"market": "europe", "extracts": "malta"}] and tool.groups([]) == []
    with patch.object(tool, "original", original), patch.object(tool.registry, "visibility", lambda: "private"):
        # A refused machine stops after two failures and stores nothing wrong.
        refusing |= {"albania", "cyprus"}
        tool.seed(plan, sorted(keys))
        assert asked == ["albania", "cyprus"] and not manifests
        try:
            tool.finish(plan)
            raise AssertionError("Recorded an incomplete day")
        except SystemExit:
            assert "latest" not in manifests
        refusing.clear()
        # A broken upload starts again. One that keeps failing stores nothing.
        refused.extend([502, 502])
        tool.seed(plan, ["albania"])
        assert not refused and "albania-261223" in manifests
        refused.extend([502]*3)
        tool.seed(plan, ["cyprus"])
        assert not refused and "cyprus-261223" not in manifests
        # A half stored day is finished before a new one, while it is recent.
        fresh = json.dumps(planned("261224", *keys))
        for stored, today, day in ((1, 25, "261224"), (2, 25, "261223"), (2, 28, "261224"), (2, 22, "261224")):
            plan.write_text(fresh)
            if stored == 2 and "malta-261223" not in manifests:
                tool.seed(Path(d)/"day.json", ["malta"])
            assert tool.resume(plan, datetime.date(2026, 12, today)) == (day == "261223")
            assert set(tool.cacheable(json.loads(plan.read_text())).values()) == {day}
            (Path(d)/"day.json").write_text(json.dumps(planned("261223", *keys)))
        plan.write_text(json.dumps(planned("261223", *keys)))
        tool.seed(plan, sorted(keys))
        assert not tool.missing(parsed)
        asked.clear()
        tool.seed(plan, sorted(keys))
        assert not asked

        # Builds read the exact bytes and the credential stays with the registry.
        assert tool.fetch(plan, "malta", target) == 0 and not asked
        assert target.read_bytes() == b"original malta" and not leaks
        broken.append(503)
        assert tool.fetch(plan, "malta", target) == 0 and not asked
        # Damage, a missing copy, an outage, no credential or a pinned release use the original.
        digest = json.loads(manifests["malta-261223"])["layers"][0]["digest"]
        good, blobs[digest] = blobs[digest], b"damaged"
        assert tool.fetch(plan, "malta", target) == 0 and asked == ["malta"]
        blobs[digest] = good
        cyprus = manifests.pop("cyprus-261223")
        assert tool.fetch(plan, "cyprus", target) == 0 and asked[1:] == ["cyprus"]
        manifests["cyprus-261223"] = cyprus
        broken.extend([500]*3)
        assert tool.fetch(plan, "malta", target) == 0 and asked[2:] == ["malta"] and not broken
        with patch.dict(os.environ, OSM_CACHE_TOKEN=""):
            assert tool.fetch(plan, "malta", target) == 0 and asked[3:] == ["malta"]
        assert tool.fetch(plan, "planet-maritime", target) == 0 and asked[4:] == ["planet-maritime"]
        refusing.add("planet-maritime")
        assert tool.fetch(plan, "planet-maritime", target) == 1
        assert not list(Path(d).glob("*.part"))

        # Another market never reads or counts these copies.
        with patch.object(tool, "MARKET", "japan"):
            asked.clear()
            assert tool.missing(parsed) == sorted(keys)
            assert tool.fetch(plan, "malta", target) == 0 and asked == ["malta"]
            tool.seed(plan, ["malta"])
            assert "japan.malta-261223" in manifests and tool.missing(parsed) == sorted(set(keys)-{"malta"})
            asked.clear()
            assert tool.fetch(plan, "malta", target) == 0 and not asked

        # Nothing is uploaded unless GitHub confirms that the package is private.
        other = Path(d)/"other.json"
        other.write_text(json.dumps(planned("261224", "malta")))
        with patch.object(tool.registry, "visibility", lambda: "public"):
            try:
                tool.seed(other, ["malta"])
                raise AssertionError("Uploaded to a public package")
            except SystemExit:
                assert "malta-261224" not in manifests

    # A plan moves only to a recent, complete day that covers all of its extracts.
    with patch.object(tool, "prune") as prune:
        tool.finish(plan)
        prune.assert_called_once_with({"261223"})
    # A recorded day is complete. Only a later one can be unfinished.
    plan.write_text(json.dumps(planned("261224", *keys)))
    assert not tool.resume(plan, datetime.date(2026, 12, 25))
    with patch.object(tool, "MARKET", "japan"):
        assert not tool.pin(plan, datetime.date(2026, 12, 25))
    today = datetime.date(2026, 12, 27)
    later = json.dumps(planned("261225", *keys), indent=1)
    plan.write_text(later)
    assert tool.pin(plan, today)
    assert plan.read_text() == json.dumps(planned("261223", *keys), indent=1)
    for text, day in ((later, datetime.date(2027, 1, 3)), (later, datetime.date(2026, 12, 22)),
                      (json.dumps(planned("261225", "malta", "france")), today)):
        plan.write_text(text)
        assert not tool.pin(plan, day) and plan.read_text() == text
    broken.append(500)
    assert not tool.pin(plan, today)

    with patch.object(tool, "MARKET", "japan"), patch.object(tool, "prune"):
        plan.write_text(json.dumps(planned("261223", "malta")))
        tool.finish(plan)
        assert {"latest", "latest-japan"} <= manifests.keys()
        plan.write_text(json.dumps(planned("261224", "malta")))
        assert tool.pin(plan, today) and tool.cacheable(json.loads(plan.read_text())) == {"malta": "261223"}

    # Pruning keeps the markers, unknown tags and every day that is still in use.
    listing = "1\tmalta-261201\n2\tmalta-261216\n3\tmalta-261223\n4\tlatest\n5\tprivacy-check\n6\t\n7\tmalta-261224\n8\tlatest-japan\n9\tjapan.kanto-261201\n"
    deleted = []

    def gh(command, **options):
        if "DELETE" in command:
            deleted.append(command[-1].split("/")[-1])
        return tool.subprocess.CompletedProcess(command, 0, listing, "")

    with patch.object(tool.subprocess, "run", gh):
        tool.prune({"261216", "261223"})
        assert deleted == ["1"], deleted
        with patch.object(tool, "MARKET", "japan"):
            tool.prune({"261216", "261223"})
    assert deleted == ["1", "9"], deleted
server.shutdown()
