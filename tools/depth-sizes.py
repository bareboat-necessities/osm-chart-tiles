# Copyright (c) 2026 Mikhail Grushinskiy
"""List the depth bytes each source adds per physical band, largest first."""
import json
from pathlib import Path
import sys


def blocks(data):
    """Yield each length-prefixed block's size, prefix included."""
    pos = 0
    while pos < len(data):
        start, size, shift = pos, 0, 0
        while True:
            byte = data[pos]
            size |= (byte & 127) << shift
            shift += 7
            pos += 1
            if byte < 128:
                break
        pos += size
        if pos > len(data):
            raise ValueError("Truncated depth pack")
        yield pos-start


def sizes(path):
    catalog = json.loads(path.read_text())
    seen, rows = set(), {}
    for tile in catalog["tiles"]:
        depth = tile.get("depth")
        if not depth or depth["sha256"] in seen:
            continue
        seen.add(depth["sha256"])
        # The generator writes blocks in source ID order.
        sources = sorted(depth.get("sources", [depth.get("source")]))
        found = list(blocks((path.parent/(depth["sha256"]+".depth.pack")).read_bytes()))
        # Surveys can store several blocks for their single source.
        if len(sources) == 1:
            found = [sum(found)]
        if len(found) != len(sources):
            raise ValueError("Depth pack does not match its sources")
        band = catalog["assets"][tile["pack"]]["band"]
        for source, size in zip(sources, found):
            rows.setdefault(source, [0]*4)[band-1] += size
    return rows


if __name__ == "__main__":
    rows = sizes(Path(sys.argv[1]))
    print("Depth bytes by source: total, then bands 1 to 4")
    for source, row in sorted(rows.items(), key=lambda item: -sum(item[1])):
        print(f"{sum(row):>10}  {source}  {' '.join(map(str, row))}")
    print(f"{sum(map(sum, rows.values())):>10}  all depth packs")
