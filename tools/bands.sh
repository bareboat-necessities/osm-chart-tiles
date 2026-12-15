#!/usr/bin/env bash
# Publish one coherent snapshot of the regional working set. The public
# chart catalog never refers to working packs or a partially uploaded band.
set -euo pipefail
source tools/release.sh
[[ $GITHUB_REPOSITORY == "$repo" && $GITHUB_REF == refs/heads/main ]]
state=$(mktemp -d)
trap 'rm -r "$state"' EXIT
mkdir "$state/input"
open_release "$catalog_tag" read
retry download_asset "$catalog_tag" catalog.json "$state/input/catalog.json"
"$exe" validate "$state/input/catalog.json"
sha=$(hash_file "$state/input/catalog.json")
matches "$catalog_tag" "$sha.catalog.json" "$sha"
chart_product
open_release "$catalog_tag" create
if jq -e 'has("catalog.json")' "$state/assets/$catalog_tag" >/dev/null; then
    retry download_asset "$catalog_tag" catalog.json "$state/active.json"
    references "$state/active.json" > "$state/live"
    check_coverage "$state/active.json" "$state/input/catalog.json"
fi
jq -r '.assets | to_entries[] | select(.key|endswith(".pack")) |
       [.value.url,.key,.value.sha256] | @tsv' "$state/input/catalog.json" > "$state/downloads"
export -f fetch hash_file
export state
xargs -n3 -P6 bash -euc 'fetch "$1" "$state/input/$2" "$3" 134217728' _ < "$state/downloads"
surface "$state/cache" broad
rm -f "$state/cache/basemap_full.tar.xz"
geography "$state/cache"
"$exe" bands "$state/input" "$state/cache" "$state/charts"
rm -r "$state/input"
publish_snapshot "$state/charts" | tee -a "$GITHUB_STEP_SUMMARY"
jq -r '.assets as $a | .tiles | group_by($a[.pack].band)[] |
       "Band \($a[.[0].pack].band) · \(length) charts · \(map(.length)|add) bytes"' "$state/check" |
    tee -a "$GITHUB_STEP_SUMMARY"
