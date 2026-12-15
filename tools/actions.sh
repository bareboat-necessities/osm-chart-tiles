#!/usr/bin/env bash
# Common transport for the producer, fallback routing and chart workers.
set -euo pipefail
source tools/release.sh
artifacts() {
    local run=$1
    [[ $run =~ ^[0-9]+$ ]]
    retry api "actions/runs/$run/artifacts?per_page=100" --paginate --slurp |
        jq '[.[].artifacts[]|select(.expired==false)|{key:.name,value:{id,digest}}]|from_entries'
}
unpack() {
    local item=$1 dest=$2 mode=$3 id digest tmp
    id=$(jq -er '.id|numbers' <<< "$item")
    digest=$(jq -er '.digest|select(test("^sha256:[a-f0-9]{64}$"))' <<< "$item")
    mkdir -p "$dest"
    tmp=$(mktemp -d)
    retry api "actions/artifacts/$id/zip" > "$tmp/artifact.zip"
    [[ sha256:$(hash_file "$tmp/artifact.zip") == "$digest" ]]
    # Materialize only regular flat files, never links, paths or programs.
    unzip -Z1 "$tmp/artifact.zip" > "$tmp/names"
    [[ $(unzip -l "$tmp/artifact.zip" | awk 'END{print $1}') -le 4294967296 ]]
    if grep -Evq '^[a-zA-Z0-9_-][a-zA-Z0-9_.+-]*$' "$tmp/names"; then echo 'Unexpected archive member' >&2; return 1; fi
    if zipinfo -l "$tmp/artifact.zip" | grep -E '^l' >/dev/null; then echo 'Unexpected symlink' >&2; return 1; fi
    case $mode in
        plan) unzip -pq "$tmp/artifact.zip" plan.json > "$dest/plan.json" ;;
        routed|chart)
            [[ $(sort -u "$tmp/names" | wc -l) == "$(wc -l < "$tmp/names")" ]]
            unzip -qq "$tmp/artifact.zip" -d "$tmp/files"
            local path name
            for path in "$tmp/files"/*; do
                name=${path##*/}
                case $mode:$name in
                    routed:*.versions|routed:*.route.zst|routed:*.json|chart:*.osea|chart:worker-*.json|chart:offshore.*.json|chart:*.osm.pbf) ;;
                    *) continue ;;
                esac
                [[ ! -e $dest/$name && -f $path && ! -L $path ]]
                mv -- "$path" "$dest/$name"
            done ;;
        *) return 1 ;;
    esac
    rm -r "$tmp"
}
dispatch() {
    local result
    result=$(jq -cn --argjson args "$2" '{ref:"main",inputs:$args}' |
        api "actions/workflows/$1.yml/dispatches" -X POST -H "X-GitHub-Api-Version: 2026-03-10" --input -)
    jq -er '.html_url' <<< "$result" >&2
    jq -er '.workflow_run_id|numbers' <<< "$result"
}
if [[ ${BASH_SOURCE[0]} == "$0" ]]; then
    [[ $1 == inputs ]]
    state=$(mktemp -d)
    trap 'rm -r "$state"' EXIT
    # A European producer exceeds one page of artifacts. Resolve the exact
    # input set for the group, including extracts routed by retry runs.
    jq -er --argjson members "$MEMBERS" '
        .jobs as $jobs |
        [$members[] as $key | $jobs[$key].inputs[]] | unique[] |
        if test("^[a-z0-9_-]+$") then . else error("invalid input key") end
    ' regions.json > "$state/inputs"
    jq -c '.[]' <<< "$RECOVERED" > "$state/retries"
    while read -r item; do
        unpack "$item" routed routed </dev/null
    done < "$state/retries"
    artifacts "$SOURCE" > "$state/list"
    while read -r key; do
        if [[ ! -f routed/$key.json ]]; then
            item=$(jq -ce --arg k "pbf-$key" '.[$k]' "$state/list") || {
                echo "Missing pbf-$key in run $SOURCE" >&2
                exit 1
            }
            unpack "$item" routed routed </dev/null
        fi
        [[ -s routed/$key.json && -f routed/$key.versions ]] || {
            echo "Incomplete routed input $key" >&2
            exit 1
        }
    done < "$state/inputs"
fi
