"""Hash the evidence separately. Measurements do not affect logical tile identity."""

from pathlib import Path
import json, sys
from distribution import put, sha, BASE, serial


def seal(root, names=("preview.png", "measurements.json")):
    catalog = root / "catalog.json"
    original = catalog.read_bytes()
    c = json.loads(original)
    for name in names:
        data = (root / name).read_bytes()
        key = sha(data) + "." + name
        put(root, key, data)
        (root / name).unlink()
        c["assets"][key] = dict(bytes=len(data), sha256=sha(data), url=BASE + key)
    del c["generation"]
    c["generation"] = sha(serial(c))
    result = serial(c)
    put(root, sha(result) + ".catalog.json", result)
    put(root, "catalog.json", result)
    (root / (sha(original) + ".catalog.json")).unlink()


if __name__ == "__main__":
    seal(Path(sys.argv[1]))
