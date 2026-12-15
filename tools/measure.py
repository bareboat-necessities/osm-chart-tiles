"""Recompress identical sections, then time C++ catalog queries."""

import argparse, subprocess, os, resource, statistics, time, json
from pathlib import Path
from audit import HEAD, ENTRY
import zstandard as zstd
from distribution import assemble


def run(root, exe, src):
    reports = [json.loads(f.read_text()) for f in src.glob("*.report.json")]
    files = sorted(src.glob("*.osea"))
    rows = []
    for f in files:
        data = f.read_bytes()
        for i in range(HEAD.unpack_from(data)[-1]):
            *_, pos, n, size = ENTRY.unpack_from(data, HEAD.size + i * ENTRY.size)
            rows.append(
                zstd.ZstdDecompressor().decompress(
                    data[pos : pos + n], max_output_size=8 << 20
                )
            )
    result = {
        "tiles": len(files),
        "sections": len(rows),
        "inputOSM": sum(r["inputBytes"] for r in reports),
        "raw": sum(map(len, rows)),
        "tileBytes": sum(f.stat().st_size for f in files),
        "peakBuildKiB": max(r["peakKiB"] for r in reports),
        "regionalSeconds": sum(r["seconds"] for r in reports),
        "levels": {},
        "queries": {},
        "packs": {},
    }
    for level in (15, 19, 22):
        z = zstd.ZstdCompressor(level=level, write_checksum=True)
        start = time.perf_counter()
        enc = [z.compress(b) for b in rows]
        elapsed = time.perf_counter() - start
        d = zstd.ZstdDecompressor()
        times = []
        for _ in range(4):
            start = time.perf_counter()
            for raw, buf in zip(rows, enc):
                if d.decompress(buf) != raw:
                    raise ValueError("codec mismatch")
            times.append(1000 * (time.perf_counter() - start))
        result["levels"][level] = dict(
            bytes=sum(map(len, enc)),
            encodeSeconds=elapsed,
            decodeMs=statistics.median(times),
            decoderBytes=d.memory_size(),
            maxFrameWindow=max(zstd.get_frame_parameters(b).window_size for b in enc),
        )
    for cap in (32, 64, 128):
        total = 0
        counts = []
        for f in files:
            size = f.stat().st_size
            if total + size > cap << 20:
                counts.append(total)
                total = 0
            total += size
        result["packs"][cap] = counts + [total]
    for scale in (0, 6000, 50000, 500000, 3000000):
        for pack in root.glob("*.pack"):
            with pack.open("rb") as f:
                os.posix_fadvise(f.fileno(), 0, 0, os.POSIX_FADV_DONTNEED)
        p = subprocess.run(
            [exe, root / "catalog.json", "--scale", str(scale), "--repeat", "6"],
            capture_output=True,
            check=True,
        )
        reads = [json.loads(t) for t in p.stderr.splitlines()]
        cold = reads[0]
        cold["peakKiB"] = max(r["peakKiB"] for r in reads)
        cold["warmMedianMs"] = statistics.median(r["ms"] for r in reads[1:])
        result["queries"][scale] = cold
    result["readerPeakKiB"] = max(q["peakKiB"] for q in result["queries"].values())
    return result


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("src", type=Path)
    p.add_argument("release", type=Path)
    p.add_argument("--reader", type=Path, default=Path("build/osea-inspect"))
    a = p.parse_args()
    print(json.dumps(run(a.release, a.reader, a.src), indent=2))
