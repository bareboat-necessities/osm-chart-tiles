#!/usr/bin/env bash
# Copyright (c) 2026 Mikhail Grushinskiy
set -euo pipefail
export OSEA_TRANSLATE=$1 OSEA_INSPECT=$2
exe=$1 reader=$2 limits=$3 surface=$4
root=$(mktemp -d)
trap 'rm -r "$root"' EXIT
export OSEA_CONFIG=$root/config
mkdir "$OSEA_CONFIG" "$root/shp"
cp config/*.json "$OSEA_CONFIG/"
fixture=tests/fixtures
reject() { if "$@" >/dev/null 2>&1; then echo "Unexpected success: $*" >&2; exit 1; fi; }
expect() { jq -e "$1" "${@:2}" >/dev/null || { echo "Condition failed: $1" >&2; exit 1; }; }
setup() {
    local view=$1 components
    shift
    "$surface" "$root/shp/land.shp" "$@"
    components=$(cd "$root/shp"; sha256sum land.* | jq -Rn '[inputs|split("  ")|{key:.[1],value:.[0]}]|from_entries')
    jq -n --argjson c "$components" '{levels:(["low","medium","high","full"]|map({key:.,value:{components:$c}})|from_entries)}' > "$OSEA_CONFIG/basemap.json"
    jq -n --argjson v "$view" '{step:0.25,shoreMetres:50,roadMetres:200,regions:{test:{view:$v}}}' > "$OSEA_CONFIG/europe.json"
}
window() {
    local test=$1 input files='[]' n=0
    shift
    out=$root/$test
    for input in "$@"; do
        cp "$fixture/$input.osm" "$root/$input.osm"
        files=$(jq -c --arg name "$input.osm" --arg hash "$(sha256sum "$root/$input.osm"|cut -d' ' -f1)" \
            '.+[{file:$name,sha256:$hash,referencesOnly:($name=="larger.osm")}]' <<< "$files")
    done
    jq --argjson inputs "$files" '.regions|.test.inputs=$inputs' "$OSEA_CONFIG/europe.json" > "$root/lock.json"
    "$exe" windows "$root" "$out" test
    dump "$out"
}
dump() {
    for p in "$1"/*.osea; do "$reader" "$p" --dump; done | jq -s . > "$root/rows"
}
rows() { expect "$1" "$root/rows"; }
pbf() {
    osmium cat -O --output-header=osmosis_replication_timestamp=2026-01-01T00:00:00Z "$fixture/$1.osm" -o "$root/$2.osm.pbf"
}
