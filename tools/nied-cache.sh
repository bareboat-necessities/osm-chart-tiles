#!/usr/bin/env bash
# Copyright (c) 2026 Mikhail Grushinskiy
# Preload reviewed originals only. The generator rechecks them on every use.
set -euo pipefail
set +x
umask 077
[[ -n ${NIED_CACHE_TOKEN:-} && ${OSEA_REFRESH_BATHYMETRY:-false} != true ]] || exit 0
root=$(cd "$(dirname "$0")/.." && pwd)
cache=${1:?cache directory}
mkdir -p "$cache"
repo=bareboat-necessities/bbn-nied-grids
# curl strips Authorization on cross-host redirects. Keep credentials off argv.
request() {
    printf 'header = "Authorization: %s"\n' "$1" |
        curl --config - -fsSL --proto '=https' --connect-timeout 10 --max-time "$2" \
        --speed-limit 32768 --speed-time 60 -H "Accept: $3" "$4"
}
basic=$(printf '%s:%s' "$GITHUB_ACTOR" "$NIED_CACHE_TOKEN" | base64 -w0)
unset NIED_CACHE_TOKEN
if ! bearer=$(request "Basic $basic" 20 application/json \
    "https://ghcr.io/token?service=ghcr.io&scope=repository:$repo:pull" | jq -er '.token | select(test("^[A-Za-z0-9._~+/=-]+$"))'); then
    echo "Private NIED cache unavailable. Using original sources."
    exit 0
fi
unset basic
fetch() (
    set -euo pipefail
    name=$1 sha=$2
    [[ $name =~ ^nied-[A-Za-z]+-2020$ && $sha =~ ^[0-9a-f]{64}$ ]] || exit 1
    dest="$cache/$name"
    if [[ -f $dest ]] && echo "$sha  $dest" | sha256sum -c --status; then exit 0; fi
    rm -f "$dest"
    tmp=$(mktemp "$cache/.nied.XXXXXXXX")
    trap 'rm -f "$tmp"' EXIT
    endpoint=https://ghcr.io/v2/$repo
    media='application/vnd.oci.image.manifest.v1+json, application/vnd.docker.distribution.manifest.v2+json'
    digest=$(request "Bearer $bearer" 30 "$media" "$endpoint/manifests/sha256-$sha" |
        jq -er 'select(.layers | length == 1) | .layers[0].digest | select(test("^sha256:[0-9a-f]{64}$"))')
    # Stream one regular file as bytes, never unpack image paths or execute it.
    request "Bearer $bearer" 600 application/octet-stream "$endpoint/blobs/$digest" |
        tar -xzO -- grid | head -c 2400000000 > "$tmp"
    echo "$sha  $tmp" | sha256sum -c --status
    mv "$tmp" "$dest"
    echo "Verified $name from GHCR"
)
pids=()
while read -r name sha; do
    fetch "$name" "$sha" &
    pids+=("$!")
done < <(jq -r '.[] | select(.region=="japan" and (.dataset|startswith("nied-")) and .redistribution=="approved" and .navigationSuitable==false) | [.dataset,.sha256] | @tsv' "$root/config/bathymetry.json")
for pid in "${pids[@]}"; do
    wait "$pid" || echo "NIED cache miss. The generator will fetch the original."
done
