"""One trusted writer. Start read-only workers as their padded inputs arrive."""

from pathlib import Path
import argparse
import json
import os
import shutil
import subprocess
import tempfile
import time
from urllib.request import Request, urlopen
from zipfile import ZipFile, BadZipFile

import publish
from coast_assemble import assemble
from distribution import serial, sha, validate, put
from evidence import seal
from incremental import content
from publish import REPO, TAG, gh, retry
from rolling import ready, reconcile, trusted_plan, SeamConflict
from sources import digest


def api(path):
    return retry(lambda: json.loads(gh("api", f"repos/{REPO}/{path}")))


def artifacts(run):
    data = {}
    page = 1
    while True:
        result = api(f"actions/runs/{run}/artifacts?per_page=100&page={page}")
        data.update({x["name"]: x for x in result["artifacts"] if not x["expired"]})
        if page * 100 >= result["total_count"]:
            return data
        page += 1


def unpack(item, dest, names=None):
    """Only accept the expected flat files. Never execute a downloaded artifact."""
    with tempfile.TemporaryDirectory() as tmp:
        archive = Path(tmp) / "download.zip"

        def get():
            with archive.open("wb") as stream:
                subprocess.run(
                    [
                        "gh",
                        "api",
                        f"repos/{REPO}/actions/artifacts/{int(item['id'])}/zip",
                    ],
                    stdout=stream,
                    check=True,
                )
            if "sha256:" + digest(archive) != item["digest"]:
                raise ValueError("artifact digest")

        retry(get)
        with ZipFile(archive) as z:
            if sum(x.file_size for x in z.infolist()) > 4 << 30:
                raise ValueError("artifact size limit")
            for x in z.infolist():
                if names is not None and x.filename not in names:
                    continue
                if Path(x.filename).name != x.filename or x.filename in (".", ".."):
                    raise ValueError("unexpected artifact path")
                with z.open(x) as src, (dest / x.filename).open("xb") as f:
                    shutil.copyfileobj(src, f)


def dispatch(workflow, inputs):
    body = dict(ref="main", inputs=inputs)
    response = subprocess.check_output(
        [
            "gh",
            "api",
            "-X",
            "POST",
            "-H",
            "X-GitHub-Api-Version: 2026-03-10",
            "--input",
            "-",
            f"repos/{REPO}/actions/workflows/{workflow}.yml/dispatches",
        ],
        input=serial(body),
    )
    job = json.loads(response)
    print("Dispatched", workflow, job["html_url"], flush=True)
    return int(job["workflow_run_id"])


def launch(source, plan, keys, recovered):
    matrix = []
    for k in keys:
        names = plan["jobs"][k]["inputs"]
        main = [n for n in names if n not in recovered]
        extra = [recovered[n] for n in names if n in recovered]
        matrix.append(
            dict(
                key=k,
                pattern="pbf-@(" + "|".join(main) + ")" if main else "",
                recovered=json.dumps(extra, separators=(",", ":")),
            )
        )
    print("Ready", keys, flush=True)
    return dispatch(
        "regional",
        dict(
            source=str(source),
            revision=os.environ["GITHUB_SHA"],
            workers=json.dumps(matrix, separators=(",", ":")),
        ),
    )


class Recovery:
    """An attached coordinator can recover failed downloads from an older producer."""

    def __init__(self, parent):
        self.parent = parent
        self.attempt = {}
        self.active = {}
        self.files = {}
        self.tick = 0

    def follow(self, listing, sources):
        # The monthly producer already has its own retry matrix.
        if str(self.parent) == os.environ.get("GITHUB_RUN_ID"):
            return
        self.tick += 1
        for run, keys in list(self.active.items()):
            files = artifacts(run)
            for key in keys.copy():
                item = files.get("pbf-" + key)
                if item:
                    self.files[key] = {k: item[k] for k in ("id", "digest")}
                    keys.remove(key)
                elif "retry-" + str(self.attempt[key]) + "-" + key in files:
                    keys.remove(key)
            if (
                keys
                and self.tick % 5 == 0
                and api(f"actions/runs/{run}")["status"] == "completed"
            ):
                # An upload can complete between the listing and status checks.
                latest = artifacts(run)
                if not any("pbf-" + k in latest for k in keys):
                    keys.clear()
            if not keys:
                del self.active[run]
        busy = {k for group in self.active.values() for k in group}
        remaining = {
            k
            for k in sources
            if "retry-1-" + k in listing
            and "pbf-" + k not in listing
            and k not in busy
            and k not in self.files
        }
        for attempt in (2, 3):
            capacity = max(0, 6 - sum(map(len, self.active.values())))
            keys = sorted(
                (k for k in remaining if self.attempt.get(k, 1) == attempt - 1),
                key=lambda k: (
                    k not in ("england", "netherlands", "sweden", "finland"),
                    k,
                ),
            )[:capacity]
            if keys:
                run = dispatch(
                    "route",
                    dict(
                        parent=str(self.parent),
                        sources=json.dumps(keys),
                        attempt=str(attempt),
                    ),
                )
                print("Retry", attempt, keys, flush=True)
                self.active[run] = set(keys)
                for k in keys:
                    self.attempt[k] = attempt
                remaining.difference_update(keys)
        for key, value in self.files.items():
            listing["pbf-" + key] = value


def await_plan(source):
    # A push rollout may start while the producer is still compiling its reader.
    for _ in range(85):
        listing = artifacts(source)
        if "plan" in listing:
            return listing
        status = api(f"actions/runs/{source}")
        if status["status"] == "completed":
            raise RuntimeError(
                f"Producer {source} ended without a plan: {status['conclusion']}"
            )
        time.sleep(30)
    raise TimeoutError(f"Producer {source} did not upload its plan")


def retired(assets, keep):
    import re

    obsolete = []
    for name, meta in assets.items():
        if name not in keep and re.fullmatch(
            r"[0-9a-f]{64}\.(catalog\.json|pack|preservation\.json|preview\.png|measurements\.json|osm\.pbf)",
            name,
        ):
            if not publish.matches(meta, name[:64]):
                raise ValueError("unverified retired asset")
            obsolete.append(name)
    return sorted(obsolete, key=lambda n: (not n.endswith(".catalog.json"), n))


class Release:
    """One release inventory per coordinator. Verify each upload at the API."""

    def __init__(self):
        self.id = int(api(f"releases/tags/{TAG}")["id"])
        self.assets = retry(publish.inventory)
        self.entry, self.prior = publish.baseline(self.assets)
        if self.entry == "previous.json":
            with tempfile.TemporaryDirectory() as tmp:
                data = serial(self.prior)
                self.write(put(Path(tmp), "catalog.json", data), True, sha(data))
                if self.fetch("catalog.json") != data:
                    raise ValueError("stable catalog recovery failed")
                self.entry = "catalog.json"

    def fetch(self, name):
        ident = int(self.assets[name]["id"])
        return retry(
            lambda: gh(
                "api",
                "-H",
                "Accept: application/octet-stream",
                f"repos/{REPO}/releases/assets/{ident}",
            )
        )

    def write(self, path, mutable, h):
        name = path.name
        first = True

        def send():
            nonlocal first
            obj = self.assets.get(name) if first else publish.inventory().get(name)
            first = False
            if publish.matches(obj, h):
                self.assets[name] = obj
                return
            if obj:
                if not mutable and obj["state"] != "starter":
                    raise ValueError("immutable asset differs: " + name)
                gh(
                    "api",
                    "--method",
                    "DELETE",
                    f"repos/{REPO}/releases/assets/{int(obj['id'])}",
                )
            url = f"https://uploads.github.com/repos/{REPO}/releases/{self.id}/assets?name={name}"
            req = Request(
                url,
                data=path.read_bytes(),
                headers={
                    "Content-Type": "application/octet-stream",
                    "Authorization": "Bearer " + os.environ["GH_TOKEN"],
                },
            )
            with urlopen(req, timeout=180) as response:
                result = json.load(response)
            if (
                result["name"] != name
                or result["size"] != path.stat().st_size
                or not publish.matches(result, h)
            ):
                raise ValueError("upload verification failed: " + name)
            self.assets[name] = result

        retry(send)

    def reserve(self, candidate):
        # Keep both live pointers, both verified immutable catalogs and every
        # referenced asset. Retire obsolete manifests before their files.
        staged = set(candidate["assets"]) | {sha(serial(candidate)) + ".catalog.json"}
        if len(self.assets.keys() | staged) < 850:
            return
        current = retry(publish.inventory)
        if current.keys() != self.assets.keys() or any(
            current[k]["id"] != self.assets[k]["id"] for k in current
        ):
            raise RuntimeError("release changed outside the coordinator")
        keep = set(staged)
        for key in ("catalog.json", "previous.json"):
            if key not in current:
                raise ValueError("missing retained pointer")
            raw = self.fetch(key)
            c = json.loads(raw)
            h = sha(raw)
            unsigned = dict(c)
            if (
                unsigned.pop("generation") != sha(serial(unsigned))
                or serial(c) != raw
                or not publish.matches(current[key], h)
                or not publish.matches(current.get(h + ".catalog.json"), h)
                or any(
                    not publish.matches(current.get(k), a["sha256"])
                    for k, a in c["assets"].items()
                )
            ):
                raise ValueError("cannot confirm retention")
            keep.add(h + ".catalog.json")
            keep.update(c["assets"])
        for name in retired(current, keep):
            gh(
                "api",
                "--method",
                "DELETE",
                f"repos/{REPO}/releases/assets/{int(current[name]['id'])}",
            )
            del self.assets[name]
            time.sleep(1)

    def commit(self, root, c, changed):
        if (
            not self.prior
            or content(c) != content(self.prior)
            or c.get("progress", {}).get("complete")
        ):
            self.reserve(c)
        result = publish.promote(
            root,
            c,
            changed,
            self.assets,
            self.entry,
            self.prior,
            writer=self.write,
            read=self.fetch,
        )
        if not result["unchanged"]:
            self.prior = c
        self.entry = "catalog.json"


def producer(run):
    if not run:
        # A rollout can attach to a running, automatic production build on main.
        # GitHub reports a running matrix as queued between worker starts.
        data = api("actions/workflows/coast.yml/runs?branch=main&per_page=30")
        matches = [
            x
            for x in data["workflow_runs"]
            if x["event"] in ("push", "schedule")
            and x["status"] in ("queued", "in_progress")
        ]
        matches.sort(key=lambda x: x["status"] != "in_progress")
        if not matches:
            print("No active automatic Europe generation")
            return None
        run = matches[0]["id"]
    meta = api(f"actions/runs/{int(run)}")
    if (
        meta["head_branch"] != "main"
        or meta["head_repository"]["full_name"] != REPO
        or meta["path"] != ".github/workflows/coast.yml"
        or meta["event"] not in ("push", "schedule", "workflow_dispatch")
    ):
        raise ValueError("untrusted producer")
    return int(run)


def activate(plan, reader, release, inbox, keys, done):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        batch = assemble(
            plan, inbox, root, jobs=keys - {"offshore"}, offshore="offshore" in keys
        )
        c, changed = reconcile(
            plan, release.prior, batch, root, reader, release.fetch, completed=done
        )
        if c["progress"]["complete"] and (
            not release.prior
            or content(c) != content(release.prior)
            or not release.prior.get("progress", {}).get("complete")
        ):
            from preview import render
            from sources import config
            from spatial import box

            views = [box(*r["view"]) for r in config("europe-v1")["regions"].values()]
            for tile in c["tiles"]:
                name = tile["pack"]
                if not (root / name).exists() and any(
                    box(*tile["display"]).intersects(v) for v in views
                ):
                    data = release.fetch(name)
                    if sha(data) != c["assets"][name]["sha256"]:
                        raise ValueError("bad preview pack")
                    (root / name).write_bytes(data)
            render(reader, root / "catalog.json", root / "preview.png")
            seal(root, ["preview.png"])
            c = json.loads((root / "catalog.json").read_bytes())
            validate(root, c, reader, retained=release.prior)
        try:
            release.commit(root, c, changed)
        except Exception as exc:
            # Never keep writing after a possibly interrupted pointer update.
            raise RuntimeError(
                "publication interrupted, resume from the release inventory"
            ) from exc
        done.update("coast-" + k if k != "offshore" else k for k in keys)
        for t in batch["tiles"]:
            (inbox / t["id"]).unlink()
        print(
            "Validated",
            sorted(keys),
            len(done),
            "regions checked,",
            len(c["tiles"]),
            "live tiles",
            flush=True,
        )


def collect(active, inbox, waiting, failed, check_status):
    for run, keys in list(active.items()):
        files = artifacts(run)
        for k in sorted(keys.copy()):
            if "chart-" + k not in files:
                continue
            item = files["chart-" + k]
            try:
                with tempfile.TemporaryDirectory(dir=inbox) as tmp:
                    stage = Path(tmp)
                    unpack(item, stage)
                    result = "worker-" + k + ".json"
                    if not (stage / result).is_file():
                        raise ValueError("missing worker result")
                    selected = [
                        f
                        for f in stage.iterdir()
                        if f.suffix == ".osea" or f.name == result
                    ]
                    if any((inbox / f.name).exists() for f in selected):
                        raise ValueError("overlapping regional artifact")
                    for f in selected:
                        f.rename(inbox / f.name)
                waiting.add(k)
            except (
                BadZipFile,
                OSError,
                ValueError,
                KeyError,
                subprocess.CalledProcessError,
            ) as exc:
                print("::error::Region artifact", k, exc, flush=True)
                failed.add(k)
            keys.remove(k)
        if not keys:
            del active[run]
        elif check_status and api(f"actions/runs/{run}")["status"] == "completed":
            # Refresh once in case the final upload raced our artifact listing.
            final = artifacts(run)
            if any("chart-" + k in final for k in keys):
                continue
            print("::error::Missing regions from run", run, sorted(keys), flush=True)
            failed.update(keys)
            del active[run]


def drain(plan, reader, release, inbox, waiting, done, failed):
    def apply(keys):
        while keys:
            try:
                activate(plan, reader, release, inbox, keys, done)
            except SeamConflict as e:
                print("Waiting for adjacent replacement", e, flush=True)
                if not keys.intersection(e.regions):
                    raise
                # Hold only the conflicting updates. Other adjacent replacements
                # may need to be published together to match one another.
                keys = keys - e.regions
                continue
            except (
                ValueError,
                KeyError,
                OSError,
                subprocess.CalledProcessError,
            ) as exc:
                if len(keys) > 1:
                    for k in sorted(keys):
                        apply({k})
                    return
                print("::error::Rejected", sorted(keys), exc, flush=True)
                failed.update(keys)
            waiting.difference_update(keys)
            return

    apply(waiting.copy())


def run(source, reader, inbox):
    listing = await_plan(source)
    unpack(listing["plan"], inbox, {"plan.json"})
    plan = trusted_plan(json.loads((inbox / "plan.json").read_bytes()))
    release = Release()
    recovery = Recovery(source)
    identity = sha(serial(plan))
    done = {
        k
        for k, v in (release.prior or {}).get("sources", {}).items()
        if v.get("planSha256") == identity
    }
    scheduled = {k.removeprefix("coast-") for k in done}
    active, waiting, failed = {}, set(), set()
    deadline = time.monotonic() + 330 * 60
    tick = 0
    final_listing = False
    while time.monotonic() < deadline:
        recovery.follow(listing, plan["sources"])
        before = len(waiting)
        tick += 1
        collect(active, inbox, waiting, failed, tick % 4 == 0)
        free = 32 - sum(map(len, active.values()))
        keys = ready(plan, listing, scheduled, free)
        if keys:
            active[launch(source, plan, keys, recovery.files)] = set(keys)
            scheduled.update(keys)
        if "offshore" not in scheduled and "chart-offshore" in listing:
            try:
                unpack(listing["chart-offshore"], inbox)
                waiting.add("offshore")
            except (
                BadZipFile,
                OSError,
                ValueError,
                KeyError,
                subprocess.CalledProcessError,
            ) as exc:
                print("::error::Offshore artifact", exc, flush=True)
                failed.add("offshore")
            scheduled.add("offshore")
        # Do not relabel the original windows just because the offshore
        # control completed first with identical bytes.
        defer = (
            waiting == {"offshore"}
            and not done
            and release.prior
            and not release.prior.get("coastalPolicy")
            and active
            and json.loads((inbox / "offshore.region.json").read_bytes())["tiles"][0][
                "sha256"
            ]
            in {
                t["sha256"] for t in release.prior["tiles"] if t["region"] == "offshore"
            }
        )
        if len(waiting) > before and not defer:
            drain(plan, reader, release, inbox, waiting, done, failed)
        if len(done) == len(plan["jobs"]) + 1:
            print("All coastal regions verified", flush=True)
            return
        if (
            not active
            and not recovery.active
            and (
                len(scheduled) == len(plan["jobs"]) + 1
                or "routing-finished" in listing
                or final_listing
                or api(f"actions/runs/{source}")["status"] == "completed"
            )
        ):
            if not final_listing and len(scheduled) < len(plan["jobs"]) + 1:
                listing = artifacts(source)
                final_listing = True
                continue
            break
        print(
            "Published or unchanged",
            len(done),
            "building",
            sum(map(len, active.values())),
            "held",
            len(waiting),
            "failed",
            len(failed),
            flush=True,
        )
        time.sleep(20 if active else 45)
        listing = artifacts(source)
    missing = (set(plan["jobs"]) | {"offshore"}) - scheduled
    raise RuntimeError(
        f"Incomplete generation: unavailable {sorted(missing)}, held {sorted(waiting)}, failed {sorted(failed)}, active {active}"
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--source", type=int, default=0)
    parser.add_argument("--reader", type=Path, default=Path("build/osea-inspect"))
    args = parser.parse_args()
    if (
        os.environ.get("GITHUB_REPOSITORY") != REPO
        or os.environ.get("GITHUB_REF") != "refs/heads/main"
    ):
        raise SystemExit("trusted main required")
    source = producer(args.source)
    if source:
        print("Following Coastal Europe", source, flush=True)
        with tempfile.TemporaryDirectory() as tmp:
            run(source, args.reader, Path(tmp))
