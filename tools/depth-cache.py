#!/usr/bin/env python3
# Copyright (c) 2026 Mikhail Grushinskiy
"""Keep reviewed depth inputs in a private registry, independent of their servers.

restore preloads the generator's cache. Any miss or failure leaves the original
source in use, and tools/bathymetry.py verifies every input again before use.
seed uploads the inputs that the registry does not hold yet.
"""
import argparse
import base64
import hashlib
import json
import os
import re
import runpy
import subprocess
import sys
import tarfile
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REGISTRY = "https://ghcr.io"
PACKAGE = "bbn-depth-sources"
REPOSITORY = "bareboat-necessities/" + PACKAGE
LIMIT = 5 << 30
MANIFESTS = ("application/vnd.oci.image.manifest.v1+json, "
             "application/vnd.docker.distribution.manifest.v2+json")


def selected(market):
    """Inputs that publication uses. tools/nied-cache.sh keeps the NIED originals."""
    return [s for s in json.loads((ROOT/"config/bathymetry.json").read_text())
            if s["region"] == market and s["redistribution"] == "approved"
            and s["navigationSuitable"] is False and not s.get("localOnly")
            and not s["dataset"].startswith("nied-")]


def cached_path(cache, source):
    """The file that acquire() in tools/bathymetry.py looks for first."""
    if source.get("rollingUrl"):
        cache = cache / source["sha256"]
    path = cache / source["dataset"]
    if "member" in source:
        return path.with_suffix(".bag" if source.get("bagMember") else
                                ".nc" if source.get("hrNetcdf") else ".tif")
    return path


def tag(source):
    """Name content by its reviewed digest, so a new edition never reuses an old copy."""
    kind, digest = (("member", source["rasterSha256"]) if "member" in source
                    else ("source", source["sha256"]))
    if not re.fullmatch("[0-9a-f]{64}", digest):
        raise ValueError("Invalid source digest")
    return f"{kind}-{digest}"


def verify(path, source, validate):
    if "member" not in source:
        return validate(path, source)
    with path.open("rb") as f:
        if hashlib.file_digest(f, "sha256").hexdigest() != source["rasterSha256"]:
            raise ValueError("Unexpected archive member")


def get(url, authorization, accept):
    request = urllib.request.Request(url, headers={"Accept": accept})
    # Blobs redirect to signed storage URLs. Never forward the credential.
    request.add_unredirected_header("Authorization", authorization)
    return urllib.request.urlopen(request, timeout=60)


def bearer(user, token):
    basic = base64.b64encode(f"{user}:{token}".encode()).decode()
    scope = urllib.parse.urlencode({"service": "ghcr.io", "scope": f"repository:{REPOSITORY}:pull"})
    with get(f"{REGISTRY}/token?{scope}", "Basic "+basic, "application/json") as r:
        return "Bearer " + json.load(r)["token"]


def manifest(source, authorization):
    """Return the only layer's digest, or None when the input is not stored."""
    try:
        with get(f"{REGISTRY}/v2/{REPOSITORY}/manifests/{tag(source)}", authorization, MANIFESTS) as r:
            layers = json.load(r)["layers"]
    except urllib.error.HTTPError as error:
        if error.code == 404:
            return None
        raise
    if len(layers) != 1 or not re.fullmatch("sha256:[0-9a-f]{64}", layers[0]["digest"]):
        raise ValueError("Unexpected image")
    return layers[0]["digest"]


def download(source, target, user, token, validate, seconds=900):
    authorization = bearer(user, token)
    digest = manifest(source, authorization)
    if not digest:
        return False
    target.parent.mkdir(parents=True, exist_ok=True)
    end = time.monotonic() + seconds
    with tempfile.TemporaryDirectory(dir=target.parent, prefix=".depth-cache-") as d:
        incoming = Path(d) / target.name
        # Stream one regular file as bytes. Never unpack image paths.
        with (get(f"{REGISTRY}/v2/{REPOSITORY}/blobs/{digest}", authorization,
                  "application/octet-stream") as r, tarfile.open(fileobj=r, mode="r|gz") as tar):
            member = tar.next()
            if not member or member.name != "grid" or not member.isreg() or member.size > LIMIT:
                raise ValueError("Unexpected image content")
            data = tar.extractfile(member)
            with incoming.open("wb") as out:
                while block := data.read(1 << 20):
                    out.write(block)
                    if time.monotonic() > end:
                        raise TimeoutError("Private copy is too slow")
        verify(incoming, source, validate)
        incoming.replace(target)
    return True


def restore(cache, sources, user, token, validate):
    """Fill gaps in the cache. Returns the number of inputs restored."""
    missing = [s for s in sources if not cached_path(cache, s).exists()]

    def one(source):
        try:
            if download(source, cached_path(cache, source), user, token, validate):
                return True
            print(f"No private copy of {source['dataset']}", flush=True)
        except Exception as error:
            print(f"Private copy of {source['dataset']} unusable: {error}", flush=True)
        return False

    with ThreadPoolExecutor(max_workers=4) as pool:
        count = sum(pool.map(one, missing))
    print(f"Restored {count} of {len(missing)} missing depth inputs from the private cache")
    return count


def await_quota():
    """Wait for the hourly reset if no GitHub API requests are left. Returns whether it waited."""
    result = subprocess.run(["gh", "api", "rate_limit", "--jq", ".resources.core|select(.remaining==0)|.reset"],
                            capture_output=True, text=True)
    if result.returncode or not result.stdout.strip().isdigit():
        return False
    pause = min(max(int(result.stdout) - time.time(), 0) + 5, 3605)
    print(f"No GitHub API requests left. Waiting {pause:.0f} s for the hourly reset", flush=True)
    time.sleep(pause)
    return True


def visibility():
    """The package's visibility, or nothing when GitHub does not say."""
    for _ in range(2):
        result = subprocess.run(["gh", "api", f"/orgs/bareboat-necessities/packages/container/{PACKAGE}",
                                 "--jq", ".visibility"], capture_output=True, text=True)
        if not result.returncode:
            return result.stdout.strip()
        print(f"Could not read the package visibility: {result.stderr.strip()[:300]}", flush=True)
        if not await_quota():
            break
    return ""


def push(name, dockerfile, directory):
    image = f"ghcr.io/{REPOSITORY}:{name}"
    (directory/"Dockerfile").write_text(dockerfile)
    subprocess.run(["docker", "build", "-q", "--provenance=false", "-t", image, str(directory)], check=True)
    try:
        # GHCR can reject a just-uploaded layer with "unknown blob". Keep the
        # image until all attempts finish so retries reuse the verified input.
        for attempt in range(3):
            try:
                subprocess.run(["docker", "push", "-q", image], check=True)
                break
            except subprocess.CalledProcessError:
                if attempt == 2:
                    raise
                delay = 5 * (2 ** attempt)
                print(f"::warning::Could not push {name}; retrying in {delay} s", flush=True)
                time.sleep(delay)
    finally:
        subprocess.run(["docker", "image", "rm", "-f", image], check=True, stdout=subprocess.DEVNULL)
        subprocess.run(["docker", "builder", "prune", "-af"], check=True, stdout=subprocess.DEVNULL)


def require_private(directory):
    """Upload only an empty marker until GitHub confirms that the package is private."""
    push("privacy-check", 'FROM scratch\nLABEL org.opencontainers.image.description='
         '"Reviewed depth inputs. Not for navigation."\n', directory)
    for _ in range(8):
        if visibility() == "private":
            return
        time.sleep(5)
    raise SystemExit("Private visibility not verified. No depth inputs uploaded.")


def label(source):
    text = f"{source['source']}. {source['edition']}. {source['license']} Unchanged input, not for navigation."
    return json.dumps(re.sub(r"[^\x20-\x7e]|[$\\\"]", "?", text))


def seed(cache, sources, user, token, acquire):
    """Store missing inputs one at a time. One unreachable server must not stop the others."""
    failed, archives, stored = [], {}, 0
    with tempfile.TemporaryDirectory(dir=cache) as d:
        require_private(Path(d))
    for index, source in enumerate(sources):
        name = source["dataset"]
        try:
            if manifest(source, bearer(user, token)):
                print(f"Already stored {name}", flush=True)
                continue
            acquire(cache, source, False, archives)
            path = cached_path(cache, source)
            with tempfile.TemporaryDirectory(dir=cache) as d:
                path.replace(Path(d)/"grid")
                if visibility() != "private":
                    raise SystemExit("The package is no longer private")
                push(tag(source), "FROM scratch\nLABEL org.opencontainers.image.description="
                     f"{label(source)}\nCOPY grid /grid\n", Path(d))
            stored += 1
            print(f"Stored {name}", flush=True)
        except Exception as error:
            failed.append(name)
            print(f"::warning::Could not store {name}: {error}", flush=True)
        finally:
            # Keep a shared archive only while a later input still needs it.
            digest = source["sha256"]
            if digest in archives and all(s["sha256"] != digest for s in sources[index+1:]):
                archives.pop(digest).unlink(missing_ok=True)
    print(f"Stored {stored} new depth inputs, {len(failed)} failed")
    return failed


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("command", choices=("restore", "seed"))
    parser.add_argument("market", choices=("australia", "japan", "europe"))
    parser.add_argument("--cache", type=Path, default=Path("cache/depth"))
    args = parser.parse_args()
    token = os.environ.pop("DEPTH_CACHE_TOKEN", "")
    user = os.environ.get("GITHUB_ACTOR", "")
    seeding = args.command == "seed"
    if not token or (not seeding and os.environ.get("OSEA_REFRESH_BATHYMETRY") == "true"):
        print("Private depth cache not used")
        return seeding
    args.cache.mkdir(parents=True, exist_ok=True)
    generator = runpy.run_path(str(ROOT/"tools/bathymetry.py"))
    sources = selected(args.market)
    if seeding:
        if os.environ.get("GITHUB_ACTIONS") != "true":
            parser.error("Seeding clears Docker's build cache. Run it from its workflow.")
        return bool(seed(args.cache, sources, user, token, generator["acquire"]))
    restore(args.cache, sources, user, token, generator["validate"])
    return False


if __name__ == "__main__":
    sys.exit(main())
