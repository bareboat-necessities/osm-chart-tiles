#!/usr/bin/env python3
# Copyright (c) 2026 Mikhail Grushinskiy
"""Fetch only the routed cells that a regional worker needs.

A routed extract is one large archive for all of its regions. Storage serves
byte ranges, so read the directory of the archive and then just the members of
the assigned cells, for several extracts at a time. The archive checks each
member with its CRC. The chart builder checks every cell and journal again with
the SHA-256 in the manifest of the extract.

usage: MEMBERS=[...] ROUTED={extract: {id, digest}} routed-inputs.py regions.json target
Any failure ends with an error. The caller then downloads the complete archives.
"""
import io
import json
import os
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
import zipfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

API = "https://api.github.com/repos/bareboat-necessities/osm-chart-tiles"
BLOCK = 1 << 18
SPAN = 64 * BLOCK
EXTRACTS, CONNECTIONS = 4, 16
PAUSES = (1, 4, 10)


class Stay(urllib.request.HTTPRedirectHandler):
    """Show a redirect instead of following it, so the token never leaves the API."""
    def redirect_request(self, *args):
        return None


def location(number):
    """The signed storage address of an artifact. It expires after some minutes."""
    request = urllib.request.Request(f"{API}/actions/artifacts/{number}/zip", headers={
        "Authorization": "Bearer "+os.environ["GH_TOKEN"], "Accept": "application/vnd.github+json",
        "User-Agent": "osea-workers"})
    try:
        with urllib.request.build_opener(Stay).open(request, timeout=30):
            raise ValueError("Expected a redirect to the storage")
    except urllib.error.HTTPError as reply:
        if reply.code != 302:
            raise
        return reply.headers["Location"]


class Remote(io.RawIOBase):
    """A remote archive as a seekable file. Loaded blocks stay in a sparse local copy."""
    def __init__(self, number, directory, connections):
        self.number, self.connections = number, connections
        self.lock, self.address = threading.Lock(), None
        self.file = tempfile.TemporaryFile(dir=directory)
        self.position, self.loaded, self.have = 0, 0, set()
        self.size = None
        self.request(0, 1)
        self.file.truncate(self.size)

    def resolve(self, old):
        with self.lock:
            if self.address == old:
                self.address = location(self.number)
            return self.address

    def request(self, start, end):
        """Read bytes start to end. Refresh the address when the storage refuses it."""
        address = self.address or self.resolve(None)
        for pause in (*PAUSES, None):
            try:
                request = urllib.request.Request(address, headers={
                    "Range": f"bytes={start}-{end-1}", "User-Agent": "osea-workers"})
                with urllib.request.urlopen(request, timeout=60) as reply:
                    found = re.fullmatch(r"bytes (\d+)-(\d+)/(\d+)", reply.headers.get("Content-Range", ""))
                    if reply.status != 206 or not found:
                        raise RuntimeError("The storage serves no byte ranges")
                    first, last, size = map(int, found.groups())
                    if self.size not in (None, size) or (first, last+1) != (start, end):
                        raise ValueError("Unexpected byte range")
                    self.size, data = size, reply.read()
                    if len(data) != end-start:
                        raise ValueError("Short byte range")
                    return data
            except (OSError, ValueError) as error:
                if pause is None:
                    raise
                time.sleep(pause)
                if isinstance(error, urllib.error.HTTPError) and error.code in (401, 403):
                    address = self.resolve(address)

    def load(self, ranges):
        """Load every missing block of the byte ranges with parallel requests."""
        blocks = sorted({b for start, end in ranges for b in range(start//BLOCK, (end+BLOCK-1)//BLOCK)} - self.have)
        spans = []
        for block in blocks:
            if spans and spans[-1][1] == block and (block-spans[-1][0])*BLOCK < SPAN:
                spans[-1][1] = block+1
            else:
                spans.append([block, block+1])

        def fetch(span):
            start, end = span[0]*BLOCK, min(span[1]*BLOCK, self.size)
            data = self.request(start, end)
            os.pwrite(self.file.fileno(), data, start)
            return len(data)
        self.loaded += sum(self.connections.map(fetch, spans))
        self.have.update(blocks)

    def readable(self):
        return True

    def seekable(self):
        return True

    def tell(self):
        return self.position

    def seek(self, offset, whence=io.SEEK_SET):
        self.position = offset + {io.SEEK_SET: 0, io.SEEK_CUR: self.position, io.SEEK_END: self.size}[whence]
        return self.position

    def readinto(self, buffer):
        end = min(self.position+len(buffer), self.size)
        if end <= self.position:
            return 0
        self.load([(self.position, end)])
        data = os.pread(self.file.fileno(), end-self.position, self.position)
        buffer[:len(data)] = data
        self.position += len(data)
        return len(data)

    def close(self):
        self.file.close()
        super().close()


def fetch(source, number, cells, target, connections):
    """Extract the manifest, the revision journal and the named cells of one extract."""
    with tempfile.TemporaryDirectory(dir=target.parent) as directory:
        with Remote(number, directory, connections) as remote, zipfile.ZipFile(io.BufferedReader(remote)) as archive:
            members = {}
            for item in archive.infolist():
                # Regular flat files only, never links, paths or duplicates.
                if (not re.fullmatch(r"[a-zA-Z0-9_-][a-zA-Z0-9_.+-]*", item.filename) or
                        item.filename in members or stat.S_IFMT(item.external_attr >> 16) not in (0, stat.S_IFREG)):
                    raise ValueError(f"Unexpected member in {source}")
                members[item.filename] = item
            journal = source+".versions"
            if journal+".zst" in members:
                journal += ".zst"
            wanted = [members[source+".json"], members[journal],
                      *(members[name] for name in sorted(cells) if name in members)]
            # A member ends where the next one starts, at the latest at the directory.
            starts = sorted(item.header_offset for item in members.values()) + [archive.start_dir]
            following = dict(zip(starts, starts[1:]))
            remote.load([(item.header_offset, following[item.header_offset]) for item in wanted])
            for item in wanted:
                with archive.open(item) as data, open(target/item.filename, "xb") as out:
                    shutil.copyfileobj(data, out, 1 << 20)
            size, loaded = remote.size, remote.loaded
    if journal.endswith(".zst"):
        subprocess.run(["zstd", "-dq", "--rm", target/journal], check=True)
    print(f"{source}: {len(wanted)-2} cells, {loaded>>20} of {size>>20} MiB", flush=True)
    return loaded, size


def main(plan, target):
    start = time.monotonic()
    jobs = json.loads(Path(plan).read_text())["jobs"]
    routed = json.loads(os.environ["ROUTED"])
    cells = {source: set() for source in routed}
    for key in json.loads(os.environ["MEMBERS"]):
        for (x, y), sources in jobs[key]["cells"]:
            for source in sources:
                cells[source].add(f"{source}.{x}.{y}.route.zst")
    if not all(re.fullmatch(r"[a-z0-9_-]+", source) and isinstance(item["id"], int) for source, item in routed.items()):
        raise ValueError("Invalid extract")
    target = Path(target)
    target.mkdir()
    # A second pool, because an extract waits for its own byte ranges.
    with ThreadPoolExecutor(EXTRACTS) as extracts, ThreadPoolExecutor(CONNECTIONS) as connections:
        try:
            done = list(extracts.map(
                lambda source: fetch(source, routed[source]["id"], cells[source], target, connections), sorted(routed)))
        except BaseException:
            for pool in (extracts, connections):
                pool.shutdown(wait=False, cancel_futures=True)
            raise
    loaded, size = map(sum, zip(*done))
    print(f"Read {loaded>>20} of {size>>20} MiB from {len(done)} extracts in {time.monotonic()-start:.0f} s")


if __name__ == "__main__":
    main(*sys.argv[1:])
