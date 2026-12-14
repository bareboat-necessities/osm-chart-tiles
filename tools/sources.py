"""Acquire sources into a content-checked local cache. Always build offline from a lock."""

import argparse, datetime, hashlib, json, shutil, subprocess, tarfile, tempfile
from pathlib import Path
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]


def config(name):
    return json.loads((ROOT / "config" / f"{name}.json").read_text())


def digest(path):
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def fetch(item, dest, refresh=False):
    dest.parent.mkdir(parents=True, exist_ok=True)
    if not dest.exists() or refresh:
        tmp = dest.with_suffix(dest.suffix + ".part")
        subprocess.run(
            [
                "curl",
                "--user-agent",
                "osm-chart-tiles/1.0 (+https://github.com/bareboat-necessities/osm-chart-tiles)",
                "--fail",
                "--location",
                # Hosted runners can lose the initial TCP connection to an
                # extract mirror (curl 7). Retry this idempotent file GET too.
                "--retry",
                "4",
                "--retry-all-errors",
                "--retry-max-time",
                "240",
                "--connect-timeout",
                "30",
                "--max-time",
                "3600" if item.get("bytes", 0) > 900 << 20 else "900",
                "--max-filesize",
                str(item.get("bytes", 900 << 20)),
                "--proto",
                "=https",
                "--silent",
                "--show-error",
                "-o",
                str(tmp),
                item["url"],
            ],
            check=True,
        )
        if "sha256" in item and digest(tmp) != item["sha256"]:
            raise ValueError("Source changed: " + item["url"])
        tmp.replace(dest)
    h = digest(dest)
    if h != item.get("sha256", h):
        raise ValueError(f"Bad digest for {dest}")
    return h


def basemap(cache):
    c = config("basemap")
    cat = cache / "cat.xml"
    fetch(c, cat)
    urls = {e.text for e in ET.parse(cat).iter("zipfile_location")}
    base = cache / "shp"
    base.mkdir(exist_ok=True)
    for spec in c["levels"].values():
        if spec["url"] not in urls:
            raise ValueError("unexpected basemap family")
        files = spec["components"]

        def valid():
            return all(
                (base / k).is_file() and digest(base / k) == v for k, v in files.items()
            )

        if valid():
            continue
        dest = cache / spec["url"].split("/")[-1]
        fetch(spec, dest)
        with tarfile.open(dest, "r:xz") as tar:
            for m in tar:
                if m.isfile() and Path(m.name).name in files:
                    with (base / Path(m.name).name).open("wb") as out:
                        shutil.copyfileobj(tar.extractfile(m), out)
        if not valid():
            raise ValueError("basemap component mismatch")


def freeze(cache, regions, refresh=False):
    plan = config("europe-v1")
    lock = cache / "lock.json"
    prior = json.loads(lock.read_text()) if lock.exists() else {}
    for name in regions:
        reg = plan["regions"][name]
        for i, item in enumerate(reg["inputs"]):
            live = item.get("refreshUrl", item.get("origin"))
            if refresh and live:
                item = reg["inputs"][i] = {"url": live, "archive": True}
            url = item["url"]
            path = (
                url.split("/")[-1]
                if url.endswith((".pbf", ".osm.gz"))
                else name + str(i) + ".osm"
            )
            if (
                not refresh
                and name in prior
                and i < len(prior[name]["inputs"])
                and prior[name]["inputs"][i]["url"] == url
            ):
                last = prior[name]["inputs"][i]
                if "sourceSha256" in last:
                    item.update(sha256=last["sourceSha256"], date=last["date"])
                else:
                    item.update(last)
            item["file"] = path
            # A positional filename can have belonged to another URL in an older plan.
            item["sha256"] = fetch(item, cache / path, "sha256" not in item)
            item.setdefault(
                "date",
                datetime.datetime.fromtimestamp(
                    (cache / path).stat().st_mtime, datetime.timezone.utc
                ).isoformat(),
            )
        prior[name] = reg
        tmp = lock.with_suffix(".tmp")
        tmp.write_text(json.dumps(prior, indent=2, sort_keys=True))
        tmp.replace(lock)
    return prior


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("cache", type=Path)
    p.add_argument("regions", nargs="*")
    p.add_argument("--refresh", action="store_true")
    p.add_argument("--bathymetry", action="store_true")
    a = p.parse_args()
    freeze(a.cache, a.regions or config("europe-v1")["regions"], a.refresh)
    basemap(a.cache)
    if a.bathymetry:
        fetch(config("etopo"), a.cache / "etopo.tif")
