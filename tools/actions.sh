#!/usr/bin/env bash
# Common transport for the producer, fallback routing and chart workers.
set -euo pipefail
source tools/release.sh
list_artifacts() {
    api "actions/runs/$1/artifacts?per_page=100" --paginate --slurp
}
artifacts() {
    local run=$1
    [[ $run =~ ^[0-9]+$ ]]
    retry list_artifacts "$run" |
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
            local -a selected=()
            if [[ $mode == routed ]]; then
                # Keep the complete revision journal for overlap resolution.
                # The native reader verifies the requested bins using the
                # per-source manifest, including legitimately empty cells.
                local source=$4
                jq -r --argjson members "$MEMBERS" --arg src "$source" '
                    .jobs as $jobs | $members[] as $key | $jobs[$key].cells[] |
                    select(.[1]|index($src)) | "\($src).\(.[0][0]).\(.[0][1]).route.zst"
                ' regions.json > "$tmp/bins"
                mapfile -t selected < <(grep -Fx -f "$tmp/bins" "$tmp/names")
                selected+=("$source.json" "$source.versions")
            fi
            unzip -qq "$tmp/artifact.zip" "${selected[@]}" -d "$tmp/files"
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
available_inputs() {
    jq -s '.[0]+.[1]' "$1" "$2"
}
missing_inputs() {
    jq -r --slurpfile available "$2" '
        .jobs as $jobs | .sources | keys[] as $k |
        select($available[0]["pbf-"+$k] == null) |
        ([$jobs[] | select(.inputs | index($k))] | length) as $count |
        "::error::No routed extract for \($k) (\($count) dependent regions)"
    ' "$1"
}
retry_list() {
    # A failure marker and a successful output can coexist after a rerun.
    # Always prefer the routed output. A missing result is never a success.
    list_artifacts "$GITHUB_RUN_ID" |
        jq -ce --argjson inputs "$SOURCES" --arg n "$ATTEMPT" '
            [.[].artifacts[] | select(.expired == false) | .name] as $files |
            [$inputs[] as $k |
            if $files | index("pbf-"+$k) then empty
            elif $files | index("retry-"+$n+"-"+$k) then $k
            else error("Missing route result for "+$k+" on attempt "+$n) end] | unique'
}
if [[ ${BASH_SOURCE[0]} == "$0" ]]; then
    state=$(mktemp -d)
    trap 'rm -r "$state"' EXIT
    if [[ $1 == retry-list ]]; then
        [[ $GITHUB_RUN_ID =~ ^[0-9]+$ ]]
        # Allow for a lag between artifact upload and API visibility.
        retry retry_list
        exit 0
    fi
    [[ $1 == inputs ]]
    # The coordinator has already enumerated the producer and retry runs.
    # Require an exact match between dispatch and planned dependencies.
    jq -er --argjson members "$MEMBERS" '
        .jobs as $jobs |
        [$members[] as $key | $jobs[$key].inputs[]] | unique[] |
        if test("^[a-z0-9_-]+$") then . else error("invalid input key") end
    ' regions.json > "$state/inputs"
    jq -er 'keys[]' <<< "$ROUTED" > "$state/supplied"
    cmp "$state/inputs" "$state/supplied"
    while read -r key; do
        item=$(jq -ce --arg k "$key" '.[$k]' <<< "$ROUTED")
        unpack "$item" routed routed "$key" </dev/null
        [[ -s routed/$key.json && -f routed/$key.versions ]] || {
            echo "Incomplete routed input $key" >&2
            exit 1
        }
    done < "$state/inputs"
fi
