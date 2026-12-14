"""Serialize release updates. Run only under the trusted workflow's publish job."""

import os, json, subprocess, sys, time
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
from distribution import validate, sha, serial, put
from incremental import content, repack

TAG = "tiles-europe-v1"
REPO = "bareboat-necessities/osm-chart-tiles"


def gh(*args):
    return subprocess.check_output(["gh", *args])


def retry(fn):
    for n in range(5):
        try:
            return fn()
        except (subprocess.CalledProcessError, OSError, ValueError):
            if n == 4:
                raise
            time.sleep(2**n)


def inventory():
    response = json.loads(gh("api", f"repos/{REPO}/releases/tags/{TAG}"))
    pages = json.loads(
        gh(
            "api",
            "--paginate",
            "--slurp",
            f'repos/{REPO}/releases/{response["id"]}/assets?per_page=100',
        )
    )
    return {x["name"]: x for page in pages for x in page}


def download(name):
    return gh("release", "download", TAG, "--pattern", name, "--output", "-")


def matches(obj, digest):
    return (obj or {}).get("state") == "uploaded" and obj.get(
        "digest"
    ) == "sha256:" + digest


def baseline(assets):
    """Use only a self-consistent manifest whose complete generation is available."""
    errors = []
    for entry in ("catalog.json", "previous.json"):
        if entry not in assets:
            continue
        try:
            if assets[entry]["state"] != "uploaded":
                raise ValueError("unfinished entry")
            raw = retry(lambda: download(entry))
            catalog = json.loads(raw)
            h = sha(raw)
            unsigned = dict(catalog)
            generation = unsigned.pop("generation")
            if (
                not matches(assets[entry], h)
                or not matches(assets.get(h + ".catalog.json"), h)
                or serial(catalog) != raw
                or generation != sha(serial(unsigned))
                or not catalog["tiles"]
            ):
                raise ValueError("bad generation or missing immutable catalog")
            for name, meta in catalog["assets"].items():
                if (
                    not matches(assets.get(name), meta["sha256"])
                    or assets[name]["size"] != meta["bytes"]
                ):
                    raise ValueError("incomplete retained asset " + name)
            for tile in catalog["tiles"]:
                if tile["pack"] not in catalog["assets"]:
                    raise ValueError("retained pack missing")
            return entry, catalog
        except (
            KeyError,
            TypeError,
            ValueError,
            OSError,
            subprocess.CalledProcessError,
        ) as exc:
            errors.append(f"{entry} {exc}")
            print("Cannot use", entry, exc)
    if errors and not all(
        assets[k]["state"] == "starter"
        for k in ("catalog.json", "previous.json")
        if k in assets
    ):
        raise ValueError("No usable release baseline. " + ", ".join(errors))
    return None, None


def publish(root, reader=None):
    c = json.loads((root / "catalog.json").read_bytes())
    validate(root, c)
    if (
        c.get("regionalBatch")
        or c.get("pilot")
        or not c["tiles"]
        or not c["availability"]
        or set(c["availability"]) != {t["region"] for t in c["tiles"]}
        or any(
            v not in ("available", "empty-nautical") for v in c["availability"].values()
        )
    ):
        raise ValueError("refusing incomplete coverage")
    immutable = sha(serial(c)) + ".catalog.json"
    if (root / immutable).read_bytes() != serial(c):
        raise ValueError("immutable catalog mismatch")
    if not any(
        r["tagName"] == TAG
        for r in json.loads(
            gh("release", "list", "--json", "tagName", "--limit", "1000")
        )
    ):
        gh(
            "release",
            "create",
            TAG,
            "--target",
            os.environ["GITHUB_SHA"],
            "--prerelease",
            "--title",
            "European OSEA regional preview v1",
            "--notes",
            "Community data for evaluation only. Not for navigation. Coverage is limited to the regions in catalog.json. Final S-101 FC verification is pending. © OpenStreetMap contributors, ODbL 1.0 https://www.openstreetmap.org/copyright • OpenSeaMap • OSMSHP 2024.4 • NOAA NCEI ETOPO 2022.",
        )
    current = retry(inventory)

    entry, prior = baseline(current)
    changed = len(c["tiles"])
    if prior is not None and content(c) != content(prior):
        c, changed = repack(root, c, prior, lambda name: retry(lambda: download(name)))
        validate(root, c, reader)
    return promote(root, c, changed, current, entry, prior)


def promote(root, c, changed, current, entry, prior, writer=None, read=None):
    if (
        c.get("pilot")
        or c.get("regionalBatch")
        or not c["tiles"]
        or (
            set(c["availability"]) != {t["region"] for t in c["tiles"]}
            or set(c["availability"].values()) - {"available", "empty-nautical"}
        )
    ):
        raise ValueError("refusing incomplete coverage")
    immutable = sha(serial(c)) + ".catalog.json"
    if (root / immutable).read_bytes() != serial(c):
        raise ValueError("immutable catalog mismatch")
    read = read or download
    uploaded = []
    unchanged = prior is not None and content(c) == content(prior)

    if (
        unchanged
        and prior.get("progress", {}).get("planSha256")
        == c.get("progress", {}).get("planSha256")
        and c.get("progress", {}).get("complete")
        and not prior.get("progress", {}).get("complete")
    ):
        unchanged = False

    def result(changed, generation):
        stats = dict(
            generation=generation,
            changedTiles=changed,
            reusedTiles=len(c["tiles"]) - changed,
            uploads=uploaded,
            unchanged=unchanged,
        )
        print(json.dumps(stats, sort_keys=True))
        if os.getenv("GITHUB_STEP_SUMMARY"):
            with open(os.environ["GITHUB_STEP_SUMMARY"], "a") as summary:
                print("### European tile publication", file=summary)
                print(
                    f"\n{changed} new or changed tiles, {stats['reusedTiles']} reused tiles and {len(uploaded)} release uploads.\n",
                    file=summary,
                )
                print(f"Generation `{generation}`", file=summary)
                for name in uploaded:
                    print(f"\n- `{name}`", file=summary)
        return stats

    def upload(path, mutable=False):
        name = path.name
        h = sha(path.read_bytes())
        if path.stat().st_size >= 2**31:
            raise ValueError("excessive release asset")
        if matches(current.get(name), h):
            return

        if writer is not None:
            writer(path, mutable, h)
            uploaded.append(name)
            return

        def send():
            obj = inventory().get(name)
            if matches(obj, h):
                return
            if obj and obj.get("state") == "starter":
                # An interrupted request can reserve a name without uploading any content.
                gh(
                    "api",
                    "--method",
                    "DELETE",
                    f"repos/{REPO}/releases/assets/{int(obj['id'])}",
                )
                obj = None
            if obj and not mutable:
                raise ValueError("immutable asset differs: " + name)
            gh(
                "release",
                "upload",
                TAG,
                str(path),
                *(["--clobber"] if mutable and obj else []),
            )
            item = inventory().get(name)
            if not matches(item, h):
                raise ValueError("upload verification failed: " + name)

        retry(send)
        uploaded.append(name)

    if unchanged:
        if entry != "catalog.json":
            # Repair a missing/broken pointer without generating new evidence or assets.
            upload(put(root, "catalog.json", serial(prior)), True)
            if retry(lambda: read("catalog.json")) != serial(prior):
                raise ValueError("entry point recovery failed")
        return result(0, prior["generation"])

    expected = set(c["assets"]) | {immutable, "catalog.json", "previous.json"}
    if len(set(current) | expected) > 1000:
        raise ValueError("staged and retained generations exceed 1000 assets")
    missing = [
        root / name
        for name, entry_meta in sorted(c["assets"].items())
        if not matches(current.get(name), entry_meta["sha256"])
    ]
    # Only independent immutable files can overlap. Wait for all verification
    # before writing either catalog or the recovery pointer.
    with ThreadPoolExecutor(max_workers=3) as pool:
        list(pool.map(upload, missing))
    upload(root / immutable)
    if prior is not None:
        upload(put(root, "previous.json", serial(prior)), True)
    # Replacement is delete + upload. Keep previous.json and all immutable objects.
    upload(root / "catalog.json", True)
    if retry(lambda: read("catalog.json")) != serial(c):
        raise ValueError("entry point mismatch")
    return result(changed, c["generation"])


if __name__ == "__main__":
    if os.environ.get("GITHUB_REPOSITORY") != REPO or os.environ.get(
        "GITHUB_REF"
    ) not in ("refs/heads/main", "refs/heads/release/tiles-europe-v1"):
        raise SystemExit("trusted branch required")
    publish(Path(sys.argv[1]), Path(sys.argv[2]))
