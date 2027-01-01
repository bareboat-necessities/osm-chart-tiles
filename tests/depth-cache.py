# Copyright (c) 2026 Mikhail Grushinskiy
"""Private copies must save downloads without ever weakening the source checks."""
import hashlib
import importlib.util
import io
import json
import os
import runpy
import subprocess
import tarfile
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from unittest.mock import patch

spec = importlib.util.spec_from_file_location("depth_cache", "tools/depth-cache.py")
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)
validate = runpy.run_path("tools/bathymetry.py")["validate"]
sha = lambda data: hashlib.sha256(data).hexdigest()


def layer(data, name="grid", kind=tarfile.REGTYPE):
    out = io.BytesIO()
    with tarfile.open(fileobj=out, mode="w:gz") as tar:
        info = tarfile.TarInfo(name)
        info.type, info.size = kind, len(data) if kind == tarfile.REGTYPE else 0
        info.linkname = "/etc/passwd" if kind == tarfile.SYMTYPE else ""
        tar.addfile(info, io.BytesIO(data))
    return out.getvalue()


images, blobs, leaks, requests = {}, {}, [], []


class Handler(BaseHTTPRequestHandler):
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
        requests.append(self.path)
        authorization = self.headers.get("Authorization")
        name = self.path.split("/")[-1]
        if self.path.startswith("/storage/"):
            if authorization:
                leaks.append(self.path)
            return self.reply(200, blobs[name])
        if self.path.startswith("/token"):
            return self.reply(200, b'{"token":"short"}') if authorization.startswith("Basic ") else self.reply(401)
        if authorization != "Bearer short":
            return self.reply(401)
        if "/manifests/" in self.path:
            if name not in images:
                return self.reply(404)
            return self.reply(200, json.dumps({"layers":[{"digest":d} for d in images[name]]}).encode())
        self.reply(307, Location="/storage/"+name)


def store(source, *layers):
    images[tool.tag(source)] = []
    for data in layers:
        digest = "sha256:"+sha(data)
        blobs[digest] = data
        images[tool.tag(source)].append(digest)


def item(name, data, **extra):
    return dict(dataset=name, sha256=sha(data), hashDomain="GeoTIFF", **extra)


server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
threading.Thread(target=server.serve_forever, daemon=True).start()
tool.REGISTRY = f"http://127.0.0.1:{server.server_port}"
with tempfile.TemporaryDirectory() as d:
    cache = Path(d)
    good, rolling = item("good", b"good"), item("rolling", b"rolling", rollingUrl="https://fixture")
    member = dict(dataset="member", sha256="1"*64, hashDomain="zip", member="a.tif", rasterSha256=sha(b"raster"))
    bag = dict(member, dataset="bag", bagMember=True)
    changed, absent = item("changed", b"reviewed"), item("absent", b"absent")
    named, link = item("named", b"named"), item("link", b"link")
    double, kept = item("double", b"double"), item("kept", b"kept")
    for source, data in ((good, b"good"), (rolling, b"rolling"), (member, b"raster"),
                         (changed, b"other edition"), (kept, b"kept")):
        store(source, layer(data))
    store(named, layer(b"named", "../grid"))
    store(link, layer(b"", kind=tarfile.SYMTYPE))
    store(double, layer(b"double"), layer(b"more"))
    (cache/"kept").write_bytes(b"local")
    every = [good, rolling, member, bag, changed, absent, named, link, double, kept]
    assert tool.restore(cache, every, "actor", "secret", validate) == 4
    files = {str(p.relative_to(cache)): p.read_bytes() for p in cache.rglob("*") if p.is_file()}
    # A bad or missing copy leaves nothing behind, so the original is fetched.
    assert files == {"good":b"good", "member.tif":b"raster", "bag.bag":b"raster", "kept":b"local",
                     f"{rolling['sha256']}/rolling":b"rolling"}, files
    assert not leaks and any(r.startswith("/storage/") for r in requests)
    # Restored inputs satisfy the generator without another download.
    acquire = runpy.run_path("tools/bathymetry.py")["acquire"]
    with patch("subprocess.run", side_effect=AssertionError("Unexpected download")):
        for source in (good, rolling, member, bag):
            assert acquire(cache, source, False) == tool.cached_path(cache, source)

    # One failed server must not stop the rest, and a shared archive must
    # survive until its last member is stored.
    pushed = []
    fresh = cache/"seed"
    fresh.mkdir()
    parts = [dict(member, dataset=f"part-{i}", rasterSha256=sha(bytes([i]))) for i in range(2)]

    def fetch(folder, source, refresh, archives):
        if source is absent:
            raise OSError("unreachable")
        if source in parts:
            archive = archives.setdefault(source["sha256"], folder/"archive")
            assert source is parts[0] or archive.exists()
            archive.touch()
            tool.cached_path(folder, source).write_bytes(bytes([parts.index(source)]))
        else:
            tool.cached_path(folder, source).write_bytes(b"new")

    def push(name, dockerfile, directory):
        pushed.append((name, (directory/"grid").read_bytes() if (directory/"grid").exists() else None))

    new = item("new", b"new")
    seeds = [dict(s, source='A "quoted" $source', edition="1", license="CC BY 4.0") for s in (good, new)]
    details = dict(source="Survey", edition="1", license="CC BY 4.0")
    for s in (*parts, absent):
        s.update(details)
    with patch.object(tool, "push", push), patch.object(tool, "visibility", lambda: "private"):
        assert tool.seed(fresh, [seeds[0], parts[0], absent, parts[1], seeds[1]],
                         "actor", "secret", fetch) == ["absent"]
    assert pushed == [("privacy-check", None), (tool.tag(parts[0]), b"\0"),
                      (tool.tag(parts[1]), b"\1"), (tool.tag(new), b"new")]
    assert not list(fresh.iterdir())
    assert "$" not in tool.label(seeds[0]) and tool.label(seeds[0]).count('"') == 2

    # A package that is not private receives the empty marker only.
    pushed.clear()
    with patch.object(tool, "push", push), patch.object(tool, "visibility", lambda: "public"), \
            patch("time.sleep"):
        try:
            tool.seed(fresh, [seeds[1]], "actor", "secret", fetch)
        except SystemExit:
            assert pushed == [("privacy-check", None)]
        else:
            raise AssertionError("Uploaded to a public package")
server.shutdown()

# A refused visibility lookup waits for the hourly reset once. Any other error,
# or a second refusal, leaves the visibility unknown so nothing is uploaded.
def reply(code, out="", err=""):
    return subprocess.CompletedProcess([], code, out, err)


refused, private = reply(1, '{"message":"API rate limit exceeded"}', "gh: API rate limit exceeded"), reply(0, "private\n")
for replies, expected, waits in (
        ([private], "private", 0),
        ([refused, reply(0, "1000\n"), private], "private", 1),
        ([refused, reply(0, "1000\n"), refused, reply(0, "")], "", 1),
        ([reply(1, err="gh: Not Found"), reply(0, "")], "", 0),
        ([refused, reply(1)], "", 0)):
    with patch("subprocess.run", side_effect=replies) as run, patch("time.sleep") as sleep, \
            patch("time.time", lambda: 900):
        assert tool.visibility() == expected
        assert run.call_count == len(replies)
        assert [c.args for c in sleep.call_args_list] == [(105,)] * waits

# Registry failures must retry the same image before removing it. Exhausted
# retries still fail the seed rather than claiming an input was stored.
with tempfile.TemporaryDirectory() as d:
    image = f"ghcr.io/{tool.REPOSITORY}:fixture"
    build = ["docker", "build", "-q", "--provenance=false", "-t", image, d]
    push = ["docker", "push", "-q", image]
    cleanup = [["docker", "image", "rm", "-f", image], ["docker", "builder", "prune", "-af"]]
    for failures in (0, 2, 3):
        error = subprocess.CalledProcessError(1, push)
        results = [None] + [error] * failures + ([None] if failures < 3 else []) + [None, None]
        with patch.object(tool.subprocess, "run", side_effect=results) as commands, \
                patch.object(tool.time, "sleep") as sleeps:
            try:
                tool.push("fixture", "FROM scratch\n", Path(d))
            except subprocess.CalledProcessError as actual:
                assert failures == 3 and actual is error
            else:
                assert failures < 3
        attempts = min(failures + 1, 3)
        assert [call.args[0] for call in commands.call_args_list] == [build] + [push] * attempts + cleanup
        assert [call.args[0] for call in sleeps.call_args_list] == [5, 10][:min(failures, 2)]
        assert (Path(d)/"Dockerfile").read_text() == "FROM scratch\n"

# Every published input has a cache name that agrees with the generator's.
for market, count in (("australia", 80), ("europe", 80), ("japan", 20)):
    sources = tool.selected(market)
    assert len(sources) >= count, (market, len(sources))
    paths = [tool.cached_path(Path("c"), s) for s in sources]
    assert len(set(paths)) == len(paths) and all(tool.tag(s) and tool.label(s) for s in sources)
print("Private depth cache checks passed")
