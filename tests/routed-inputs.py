# Copyright (c) 2026 Mikhail Grushinskiy
"""A worker reads a few cells of a large archive and rejects anything unexpected."""
import contextlib
import importlib.util
import io
import json
import os
import subprocess
import tempfile
import threading
import zipfile
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from unittest.mock import patch

spec = importlib.util.spec_from_file_location("routed_inputs", "tools/routed-inputs.py")
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)
archives, requests, faults, leaks = {}, [], [], []
current = [0]


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    def reply(self, code, body=b"", **headers):
        self.send_response(code)
        for key, value in headers.items():
            self.send_header(key.replace("_", "-"), value)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        authorization = self.headers.get("Authorization")
        if self.path.startswith("/api/"):
            if authorization != "Bearer fixture":
                return self.reply(401)
            current[0] += 1
            number = self.path.split("/")[-2]
            return self.reply(302, Location=f"http://127.0.0.1:{server.server_port}/storage/{number}?signature={current[0]}")
        if authorization:
            leaks.append(self.path)
        data = archives[self.path.split("/")[-1].split("?")[0]]
        fault = faults.pop() if faults else None
        if isinstance(fault, int):
            return self.reply(fault)
        if fault == "whole":
            return self.reply(200, data)
        start, end = map(int, self.headers["Range"].removeprefix("bytes=").split("-"))
        end = min(end, len(data)-1)
        requests.append(end+1-start)
        self.reply(206, data[start:end+1], Content_Range=f"bytes {start}-{end}/{len(data)}")


def archive(files, link=None):
    out = io.BytesIO()
    with zipfile.ZipFile(out, "w", zipfile.ZIP_STORED) as z:
        for name, data in files:
            item = zipfile.ZipInfo(name)
            item.external_attr = (0o120777 if name == link else 0o100644) << 16
            z.writestr(item, data)
    return out.getvalue()


server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
server.handle_error = lambda *args: None  # the client leaves a wrong reply unread
threading.Thread(target=server.serve_forever, daemon=True).start()
journal = os.urandom(4096)
packed = subprocess.run(["zstd", "-qc"], input=journal, capture_output=True, check=True).stdout
cells = {f"a.{x}.{y}.route.zst": os.urandom(400_000) for x in range(6) for y in range(6)}
large = [*cells.items(), ("a.json", b"{}"), ("a.versions.zst", packed)]
plan = {"jobs": {"west": {"cells": [[[0, 0], ["a", "b"]], [[5, 5], ["a"]]]}, "east": {"cells": [[[3, 3], ["a"]]]},
                 "far": {"cells": [[[4, 4], ["a"]]]}}}
with tempfile.TemporaryDirectory() as root, patch.object(tool, "API", f"http://127.0.0.1:{server.server_port}/api"), \
        patch.object(tool, "PAUSES", (0, 0, 0)):
    root = Path(root)
    (root/"regions.json").write_text(json.dumps(plan))
    environment = {"GH_TOKEN": "fixture", "MEMBERS": '["west","east"]',
                   "ROUTED": '{"a":{"id":1,"digest":"x"},"b":{"id":2,"digest":"y"}}'}

    def run(name):
        requests.clear()
        with patch.dict(os.environ, environment), contextlib.redirect_stdout(io.StringIO()):
            tool.main(root/"regions.json", root/name)
        return {p.name: p.read_bytes() for p in (root/name).iterdir()}

    def rejected(name, error):
        try:
            run(name)
        except error:
            return
        raise AssertionError(f"{name} was accepted")

    archives["1"] = archive(large)
    # Older producers did not compress the journal. A cell can also be empty.
    archives["2"] = archive([("b.json", b"{}"), ("b.versions", b"")])
    expected = {name: cells[name] for name in ("a.0.0.route.zst", "a.5.5.route.zst", "a.3.3.route.zst")}
    expected |= {"a.json": b"{}", "a.versions": journal, "b.json": b"{}", "b.versions": b""}
    assert run("good") == expected
    assert sum(requests) < len(archives["1"])/3, sum(requests)
    # An expired address and a passing storage error are both repaired.
    faults[:] = [403, 500, 403]
    before = current[0]
    assert run("repaired") == expected
    assert current[0] > before+2 and not faults
    assert not leaks
    # Everything else is an error, so that the caller takes the whole archives.
    faults[:] = ["whole"]
    rejected("whole", RuntimeError)
    faults[:] = [404]*20
    rejected("missing", OSError)
    faults.clear()
    good = archives["1"]
    at = good.index(cells["a.3.3.route.zst"])
    archives["1"] = good[:at] + bytes([good[at] ^ 1]) + good[at+1:]
    rejected("damaged", zipfile.BadZipFile)
    for name, files, link in (("path", [*large, ("../a.9.9.route.zst", b"")], None), ("link", large, "a.json"),
                              ("no-manifest", large[:-2], None)):
        archives["1"] = archive(files, link)
        rejected(name, (ValueError, KeyError))
server.shutdown()
print("Routed inputs passed")
