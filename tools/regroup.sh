#!/usr/bin/env bash
# One-time, read-only import of the live European dataset. The coordinator
# and installer never consult this source.
set -euo pipefail
source tools/release.sh
[[ $GITHUB_REPOSITORY == "$repo" && $GITHUB_REF == refs/heads/main ]]
state=$(mktemp -d)
trap 'rm -r "$state"' EXIT
open_release "$catalog_tag" create
if jq -e 'has("catalog.json")' "$state/assets/$catalog_tag" >/dev/null; then
    baseline
    echo 'Regional catalog already published and verified'
    exit 0
fi

src=$state/input
mkdir "$src"
origin=tiles-europe-v1
open_release "$origin" read
retry download_asset "$origin" catalog.json "$src/catalog.json"
matches "$origin" "$(hash_file "$src/catalog.json").catalog.json" "$(hash_file "$src/catalog.json")"
./osea-inspect "$src/catalog.json" --catalog-only
# Download only referenced content, never URLs or paths from the source.
jq -er --slurpfile assets "$state/assets/$origin" '
    .assets | to_entries[] | . as $a | $assets[0][.key] |
    if ($a.key | test("^[a-f0-9]{64}\\.(pack|preservation\\.json|osm\\.pbf|preview\\.png|measurements\\.json)$")) and
       .state=="uploaded" and .size==$a.value.bytes and .size>0 and .size<=134217728 and
       .digest==("sha256:"+$a.value.sha256) and .digest==("sha256:"+$a.key[0:64])
    then $a.key else error("invalid source asset "+$a.key) end' "$src/catalog.json" > "$state/keys"
get_source() {
    local key=$1
    fetch "https://github.com/$repo/releases/download/$origin/$key" "$src/$key" "${key%%.*}" 134217728
}
export -f get_source fetch hash_file
export origin src repo
xargs -P 4 -n 1 bash -euc 'get_source "$1"' _ < "$state/keys"

"$exe" repack "$src" "$state/product"
"$exe" unchanged "$src/catalog.json" "$state/product/catalog.json" | grep -qx yes
rm -r "$src"
./osea-inspect "$state/product/catalog.json" --catalog-only
publish_snapshot "$state/product" | tee -a "$GITHUB_STEP_SUMMARY"
