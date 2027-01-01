#!/usr/bin/env python3
# Copyright (c) 2026 Mikhail Grushinskiy
"""Keep dated Geofabrik extracts in a private registry, independent of their server.

Geofabrik refuses some build machines for a long time. seed stores one day of
extracts of one market with a few machines. pin moves a new plan to that day.
fetch reads an extract from the registry, and any miss or failure uses the
original server.
"""
import argparse
import datetime
import hashlib
import importlib.util
import json
import os
import re
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.parse
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
spec = importlib.util.spec_from_file_location("depth_cache", ROOT/"tools/depth-cache.py")
registry = importlib.util.module_from_spec(spec)
spec.loader.exec_module(registry)
registry.PACKAGE = "bbn-osm-extracts"
registry.REPOSITORY = "bareboat-necessities/" + registry.PACKAGE

URL = re.compile(r"(https://download\.geofabrik\.de/[a-z0-9/-]+-)(\d{6})\.osm\.pbf")
KEY = re.compile(r"[a-z0-9]+(-[a-z0-9]+)*")
MANIFEST = "application/vnd.oci.image.manifest.v1+json"
LIMIT = 5 << 30
GROUP = 4
MAX_AGE = 10
RESUME_AGE = 4
MARKETS = ("europe", "japan", "australia")
MARKET = os.environ.get("OSEA_MARKET") or MARKETS[0]


def cacheable(plan):
    """The dated Geofabrik extracts of a plan. Other inputs have their own pinned release."""
    found = {}
    for key, url in plan["sources"].items():
        if match := URL.fullmatch(url):
            if not KEY.fullmatch(key):
                raise ValueError("Invalid extract name")
            found[key] = match[2]
    return found


def tag(key, day):
    """Two markets can use one name for different extracts. Europe has no prefix."""
    return f"{key}-{day}" if MARKET == MARKETS[0] else f"{MARKET}.{key}-{day}"


def marker():
    """The tag that names the last complete day of a market."""
    return "latest" if MARKET == MARKETS[0] else "latest-"+MARKET


def age(day, today=None):
    taken = datetime.datetime.strptime(day, "%y%m%d").date()
    return ((today or datetime.datetime.now(datetime.timezone.utc).date()) - taken).days


def move(path, day):
    """Point every dated extract of a plan at one day. Returns whether that changed it."""
    text = path.read_text()
    changed = URL.sub(lambda m: f"{m[1]}{day}.osm.pbf", text)
    path.write_text(changed)
    return changed != text


def authorize(actions="pull"):
    token, user = os.environ.get("OSM_CACHE_TOKEN"), os.environ.get("GITHUB_ACTOR", "")
    if not token:
        raise OSError("no credential")
    basic = registry.base64.b64encode(f"{user}:{token}".encode()).decode()
    scope = urllib.parse.urlencode({"service": "ghcr.io", "scope": f"repository:{registry.REPOSITORY}:{actions}"})
    with registry.get(f"{registry.REGISTRY}/token?{scope}", "Basic "+basic, "application/json") as r:
        return "Bearer " + json.load(r)["token"]


def read_manifest(name, authorization):
    """Return a stored manifest, or None when the registry does not hold it."""
    try:
        with registry.get(f"{registry.REGISTRY}/v2/{registry.REPOSITORY}/manifests/{name}",
                          authorization, MANIFEST) as r:
            return json.load(r)
    except urllib.error.HTTPError as error:
        if error.code == 404:
            return None
        raise


def download(key, day, target, seconds=900):
    """Stream one extract. The registry names it by its SHA-256, which is checked here."""
    authorization = authorize()
    found = read_manifest(tag(key, day), authorization)
    if not found:
        return False
    layers = found["layers"]
    if len(layers) != 1 or not re.fullmatch("sha256:[0-9a-f]{64}", layers[0]["digest"]):
        raise ValueError("Unexpected content")
    digest, size, end = hashlib.sha256(), 0, time.monotonic() + seconds
    part = target.with_name(target.name+".part")
    try:
        with (registry.get(f"{registry.REGISTRY}/v2/{registry.REPOSITORY}/blobs/{layers[0]['digest']}",
                           authorization, "application/octet-stream") as r, part.open("wb") as out):
            while block := r.read(1 << 20):
                size += len(block)
                if size > LIMIT:
                    raise ValueError("Too large")
                if time.monotonic() > end:
                    raise TimeoutError("Private copy is too slow")
                digest.update(block)
                out.write(block)
        if "sha256:"+digest.hexdigest() != layers[0]["digest"]:
            raise ValueError("Damaged copy")
        part.replace(target)
    finally:
        part.unlink(missing_ok=True)
    return True


def original(plan, key, target):
    return subprocess.run(["bash", str(ROOT/"tools/sources.sh"), "extract", str(plan), key, str(target)]).returncode


def fetch(path, key, target):
    day = cacheable(json.loads(path.read_text())).get(key)
    if day:
        for attempt in range(3):
            try:
                if download(key, day, target):
                    print(f"Read {key} of {day} from the private cache", flush=True)
                    return 0
                print(f"No private copy of {key} of {day}", flush=True)
                break
            except Exception as error:
                print(f"Private copy of {key} unusable: {error}", flush=True)
                if isinstance(error, OSError) and attempt < 2 and os.environ.get("OSM_CACHE_TOKEN"):
                    time.sleep(2 * (attempt+1))
                else:
                    break
    return original(path, key, target)


def pin(path, today=None):
    """Move a plan to the last completely stored day. Returns whether it changed."""
    wanted = cacheable(json.loads(path.read_text()))
    try:
        latest = read_manifest(marker(), authorize())
        if not latest:
            raise ValueError("nothing stored yet")
        day, stored = latest["annotations"]["day"], set(latest["annotations"]["extracts"].split(","))
        if not 0 <= age(day, today) <= MAX_AGE:
            raise ValueError(f"the stored day {day} is {age(day, today)} days old")
        if missing := wanted.keys() - stored:
            raise ValueError(f"{len(missing)} extracts are not stored")
    except Exception as error:
        print(f"Private extracts not used for the plan: {error}")
        return False
    print(f"The plan uses the privately stored extracts of {day}")
    return move(path, day)


def stored_tags():
    """All tags of the package, in the pages of the registry."""
    authorization, tags = authorize(), []
    while True:
        query = urllib.parse.urlencode({"n": 1000, **({"last": tags[-1]} if tags else {})})
        with registry.get(f"{registry.REGISTRY}/v2/{registry.REPOSITORY}/tags/list?{query}",
                          authorization, "application/json") as r:
            page = json.load(r).get("tags") or []
        if not page or page[-1] in tags:
            return tags
        tags += page


def resume(path, today=None):
    """Finish a recent day that an earlier run left half stored, not a new one."""
    wanted = cacheable(json.loads(path.read_text()))
    latest = read_manifest(marker(), authorize())
    recorded = latest["annotations"]["day"] if latest else ""
    tags = set(stored_tags())
    for day in sorted({t[-6:] for t in tags if re.fullmatch(r".+-\d{6}", t)}, reverse=True):
        found = sum(tag(key, day) in tags for key in wanted)
        if day > recorded and 0 <= age(day, today) <= RESUME_AGE and found * 2 >= len(wanted):
            print(f"{found} of {len(wanted)} extracts of {day} are stored", file=sys.stderr)
            return move(path, day)
    return False


def curl(method, url, authorization, *args):
    """Keep the credential off the command line. Returns the response headers."""
    if "\n" in url or '"' in url:
        raise ValueError("Invalid address")
    # Small blocks of a stalled upload must not hold a machine for hours.
    return subprocess.run(
        ["curl", "--config", "-", "-fsS", "--request", method, "--connect-timeout", "20", "--max-time", "1500",
         "--speed-limit", "32768", "--speed-time", "60", "-D", "-", "-o", "/dev/null", *args],
        input=f'url = "{url}"\nheader = "Authorization: {authorization}"\n',
        check=True, capture_output=True, text=True).stdout


def upload(path, digest):
    """A stalled upload starts again with a new address and credential."""
    for attempt in range(3):
        try:
            return upload_once(path, digest, authorize("pull,push"))
        except (OSError, ValueError, subprocess.CalledProcessError) as error:
            if attempt == 2:
                raise
            print(f"Uploading again: {error}", flush=True)
            time.sleep(5 * (attempt+1))


def upload_once(path, digest, authorization):
    base = f"{registry.REGISTRY}/v2/{registry.REPOSITORY}/blobs/uploads/"
    reply = curl("POST", base, authorization, "--data-binary", "")
    found = re.findall(r"(?im)^location: *(\S+)", reply)
    if not found:
        raise ValueError("No upload address")
    address = urllib.parse.urljoin(base, found[-1])
    if urllib.parse.urlsplit(address)[:2] != urllib.parse.urlsplit(registry.REGISTRY)[:2]:
        raise ValueError("Unexpected upload address")
    address += ("&" if "?" in address else "?") + urllib.parse.urlencode({"digest": digest})
    curl("PUT", address, authorization, "-H", "Content-Type: application/octet-stream", "--upload-file", str(path))


def publish(name, path, annotations):
    """Store a file as the only layer of a tagged manifest."""
    with tempfile.TemporaryDirectory(dir=path.parent) as d:
        config = Path(d)/"config"
        config.write_text("{}")
        described = []
        for file in (config, path):
            with file.open("rb") as f:
                digest = "sha256:" + hashlib.file_digest(f, "sha256").hexdigest()
            upload(file, digest)
            described.append({"mediaType": "application/vnd.oci.image.config.v1+json" if file is config
                              else "application/octet-stream", "digest": digest, "size": file.stat().st_size})
        manifest = Path(d)/"manifest"
        manifest.write_text(json.dumps({
            "schemaVersion": 2, "mediaType": MANIFEST, "config": described[0], "layers": described[1:],
            "annotations": {"org.opencontainers.image.licenses": "ODbL-1.0",
                            "org.opencontainers.image.description":
                            "OpenStreetMap data, © OpenStreetMap contributors, extracted by Geofabrik", **annotations}}))
        curl("PUT", f"{registry.REGISTRY}/v2/{registry.REPOSITORY}/manifests/{name}", authorize("pull,push"),
             "-H", f"Content-Type: {MANIFEST}", "--data-binary", f"@{manifest}")


def missing(plan):
    authorization = authorize()
    return [key for key, day in sorted(cacheable(plan).items())
            if not read_manifest(tag(key, day), authorization)]


def groups(keys):
    """Small groups, so a refused machine holds back few extracts."""
    count = -(-len(keys)//GROUP)
    return [{"market": MARKET, "extracts": ",".join(keys[i::count])} for i in range(count)]


def seed(path, keys):
    """Store extracts one at a time. A refused machine leaves the rest to a fresh one."""
    plan = json.loads(path.read_text())
    days, refused = cacheable(plan), 0
    for key in keys:
        name = tag(key, days[key])
        with tempfile.TemporaryDirectory(dir=path.parent) as d:
            try:
                if read_manifest(name, authorize()):
                    print(f"Already stored {name}", flush=True)
                    continue
                file, start = Path(d)/"extract", time.monotonic()
                if original(path, key, file):
                    print(f"::warning::Could not download {name}", flush=True)
                    refused += 1
                    if refused == 2:
                        print("This machine is refused. A fresh one takes over.", flush=True)
                        return
                    continue
                refused, loaded = 0, time.monotonic()
                if registry.visibility() != "private":
                    raise SystemExit("The package is not private")
                publish(name, file, {})
                print(f"Stored {name}, {file.stat().st_size>>20} MiB, "
                      f"download {loaded-start:.0f} s, upload {time.monotonic()-loaded:.0f} s", flush=True)
            except (OSError, ValueError, subprocess.CalledProcessError) as error:
                print(f"::warning::Could not store {name}: {error} {getattr(error, 'stderr', '')}", flush=True)


def finish(path):
    """Record a complete day. Builds use only complete days."""
    plan = json.loads(path.read_text())
    if absent := missing(plan):
        raise SystemExit(f"Not stored: {', '.join(absent)}")
    days = cacheable(plan)
    if len(set(days.values())) != 1:
        raise SystemExit("Expected extracts of one day")
    before, day = read_manifest(marker(), authorize()), next(iter(days.values()))
    if before and before["annotations"]["day"] > day:
        raise SystemExit("A newer day is already recorded")
    with tempfile.TemporaryDirectory() as d:
        file = Path(d)/"day"
        file.write_text(day+"\n")
        publish(marker(), file, {"day": day, "extracts": ",".join(sorted(days))})
    print(f"Recorded {len(days)} extracts of {day}")
    prune({day, before["annotations"]["day"]} if before else {day})


def prune(keep):
    """Remove older extracts of this market. The last two recorded days stay for resumes."""
    api = f"/orgs/bareboat-necessities/packages/container/{registry.PACKAGE}/versions"
    listing = subprocess.run(["gh", "api", api+"?per_page=100", "--paginate", "--jq",
                              ".[]|[.id,(.metadata.container.tags|join(\",\"))]|@tsv"], capture_output=True, text=True)
    removed, own = 0, re.escape(tag("", "")[:-1]) + KEY.pattern + r"-(\d{6})"
    for line in listing.stdout.splitlines():
        number, _, tags = line.partition("\t")
        days = [re.fullmatch(own, t) for t in tags.split(",")]
        # Never touch the markers, other markets, unknown tags or a day that a build may use.
        if all(days) and all(m[2] < min(keep) for m in days):
            done = subprocess.run(["gh", "api", "-X", "DELETE", f"{api}/{number}"], capture_output=True, text=True)
            removed += not done.returncode
    if listing.returncode:
        print(f"::warning::Could not list older extracts: {listing.stderr.strip()[:200]}")
    print(f"Removed {removed} older extracts")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("command", choices=("fetch", "pin", "move", "private", "resume", "missing", "seed", "finish"))
    parser.add_argument("plan", type=Path)
    parser.add_argument("extract", nargs="?")
    parser.add_argument("target", nargs="?", type=Path)
    args = parser.parse_args()
    if MARKET not in MARKETS:
        parser.error("Unknown market")
    if args.command == "fetch":
        return fetch(args.plan, args.extract, args.target)
    if args.command == "pin":
        pin(args.plan)
    elif args.command == "move":
        if not re.fullmatch(r"\d{6}", args.extract):
            parser.error("Expected a day")
        move(args.plan, args.extract)
    elif args.command == "resume":
        resume(args.plan)
    elif args.command == "private":
        with tempfile.TemporaryDirectory() as d:
            registry.require_private(Path(d))
    elif args.command == "missing":
        print(json.dumps(groups(missing(json.loads(args.plan.read_text())))))
    elif args.command == "seed":
        seed(args.plan, args.extract.split(","))
    else:
        finish(args.plan)
    return 0


if __name__ == "__main__":
    sys.exit(main())
