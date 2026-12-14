"""Serialize release updates. Run only under the trusted workflow's publish job."""

import os, json, subprocess, sys, time, tempfile
from pathlib import Path
from distribution import validate, sha, serial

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


def publish(root):
    c = json.loads((root / "catalog.json").read_bytes())
    validate(root, c)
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

    def upload(path, mutable=False):
        name = path.name
        h = sha(path.read_bytes())
        if path.stat().st_size >= 2**31:
            raise ValueError("excessive release asset")

        def send():
            obj = inventory().get(name)
            if obj and obj.get("digest") == "sha256:" + h:
                return
            if obj and not mutable:
                raise ValueError("immutable asset differs: " + name)
            gh("release", "upload", TAG, str(path), *(["--clobber"] if mutable else []))
            item = inventory().get(name, {})
            if item.get("digest") != "sha256:" + h and sha(download(name)) != h:
                raise ValueError("upload mismatch")

        retry(send)

    expected = set(c["assets"]) | {immutable, "catalog.json", "previous.json"}
    if len(set(current) | expected) > 1000:
        raise ValueError("staged and retained generations exceed 1000 assets")
    prior = None
    for name in ("catalog.json", "previous.json"):
        if name in current:
            old = retry(lambda: download(name))
            value = json.loads(old)
            if sha(serial(value)) + ".catalog.json" not in current:
                raise ValueError("missing retained catalog")
            if value["generation"] != c["generation"]:
                prior = old
                break
    for name in sorted(c["assets"]):
        upload(root / name)
    upload(root / immutable)
    if prior:
        (root / "previous.json").write_bytes(prior)
        upload(root / "previous.json", True)
    # Replacement is delete + upload. Keep previous.json and all immutable objects.
    upload(root / "catalog.json", True)
    if retry(lambda: download("catalog.json")) != serial(c):
        raise ValueError("entry point mismatch")
    print("Verified", len(c["assets"]), "data/report assets and", immutable, "on", TAG)


if __name__ == "__main__":
    if os.environ.get("GITHUB_REPOSITORY") != REPO or os.environ.get(
        "GITHUB_REF"
    ) not in ("refs/heads/main", "refs/heads/release/tiles-europe-v1"):
        raise SystemExit("trusted branch required")
    publish(Path(sys.argv[1]))
