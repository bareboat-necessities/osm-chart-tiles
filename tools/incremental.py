"""Keep verified published slices in place. Pack only new or changed tile bytes."""

from collections import defaultdict
from copy import deepcopy

from distribution import BASE, MAX, put, serial, sha, validate


def content(c):
    # Release decisions follow the chart and its interpretation. Acquisition
    # times, benchmark results, source archive headers and Git SHAs vary per run.
    result = {
        k: v
        for k, v in c.items()
        if k
        not in (
            "regions",
            "sources",
            "tiles",
            "assets",
            "generatorRevision",
            "sourceInventory",
            "extractIndexSha256",
            "progress",
            "generation",
        )
    }
    result["coverage"] = {
        name: {k: v for k, v in region.items() if k != "inputs"}
        for name, region in c.get("regions", {}).items()
    }
    result["tiles"] = {
        t["id"]: {k: v for k, v in t.items() if k not in ("url", "pack", "offset")}
        for t in c["tiles"]
    }
    return result


def repack(root, candidate, previous, fetch_pack, target=96 << 20):
    """Build a complete local catalog against old immutable packs and new slices."""
    if not 0 < target <= MAX:
        raise ValueError("invalid pack target")
    out = deepcopy(candidate)
    old = {t["id"]: t for t in previous["tiles"]}
    assets = out["assets"] = {
        name: value
        for name, value in out["assets"].items()
        if not name.endswith(".pack")
    }
    shared = defaultdict(list)
    pending = []
    buf = bytearray()
    changed = 0

    def flush():
        if not buf:
            return
        h = sha(buf)
        name = h + ".pack"
        put(root, name, buf)
        assets[name] = dict(url=BASE + name, sha256=h, bytes=len(buf))
        for t in pending:
            t.update(pack=name, url=BASE + name)
        pending.clear()
        buf.clear()

    for t in out["tiles"]:
        prev = old.get(t["id"])
        if prev and (t["sha256"], t["length"]) == (prev["sha256"], prev["length"]):
            p = prev["pack"]
            t.update(pack=p, offset=prev["offset"], url=BASE + p)
            shared[p].append(t)
            continue
        changed += 1
        if t["length"] > target:
            raise ValueError("tile exceeds pack target")
        if len(buf) + t["length"] > target or (
            out.get("progress") and pending and pending[-1]["region"] != t["region"]
        ):
            flush()
        with (root / t["pack"]).open("rb") as f:
            f.seek(t["offset"])
            raw = f.read(t["length"])
        if sha(raw) != t["sha256"]:
            raise ValueError("new tile digest")
        t["offset"] = len(buf)
        pending.append(t)
        buf.extend(raw)
    flush()

    for name, tiles in shared.items():
        a = previous["assets"][name]
        if (
            name != a["sha256"] + ".pack"
            or len(name) != 69
            or any(ch not in "0123456789abcdef" for ch in a["sha256"])
            or a["url"] != BASE + name
            or not 0 < a["bytes"] <= MAX
        ):
            raise ValueError("bad retained pack")
        if fetch_pack is not None and not (root / name).exists():
            put(root, name, fetch_pack(name))
        meta = assets[name] = {k: a[k] for k in ("url", "sha256", "bytes")}
        # Superseded bytes are explicitly accounted for, never returned as tiles.
        end = 0
        for t in sorted(tiles, key=lambda t: t["offset"]):
            if t["offset"] > end:
                meta.setdefault("unused", []).append([end, t["offset"] - end])
            end = t["offset"] + t["length"]
        if end < a["bytes"]:
            meta.setdefault("unused", []).append([end, a["bytes"] - end])
    out.pop("generation")
    out["generation"] = sha(serial(out))
    validate(root, out, retained=previous if fetch_pack is None else None)
    data = serial(out)
    put(root, sha(data) + ".catalog.json", data)
    put(root, "catalog.json", data)
    return out, changed
