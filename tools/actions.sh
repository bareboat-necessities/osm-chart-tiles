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
    tmp=$(mktemp -d "$state/unpack.XXXXXXXX")
    retry api "actions/artifacts/$id/zip" > "$tmp/artifact.zip"
    rm -f "$state/retry.tmp"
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
                if [[ -n ${5:-} ]]; then LC_ALL=C sort -u "$tmp/bins" > "$5"; fi
                mapfile -t selected < <(grep -Fx -f "$tmp/bins" "$tmp/names")
                # Producers from before the compressed journal can still be resumed.
                local journal=$source.versions
                if grep -Fxq "$journal.zst" "$tmp/names"; then journal+=.zst; fi
                selected+=("$source.json" "$journal")
            fi
            unzip -qq "$tmp/artifact.zip" "${selected[@]}" -d "$tmp/files"
            if [[ $mode == routed && $journal == *.zst ]]; then zstd -dq --rm "$tmp/files/$journal"; fi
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
# A production run may start with fewer working cells than the published
# bands or a newly expanded frozen footprint. Repack once when every
# previously published and newly expected cell is available, even while
# unrelated regional refreshes are still queued. The scale publisher
# independently checks coverage against the live public catalog again.
watch_public_coverage() {
    local index=$state/public-start.json
    if open_release "$public_tag" read &&
       jq -e 'has("catalog.json")' "$state/assets/$public_tag" >/dev/null; then
        retry download_asset "$public_tag" catalog.json "$index" || return 0
        frozen_coverage > "$state/public-expected.json"
        jq -e --slurpfile expected "$state/public-expected.json" '
            select((.sourceRegions|type)=="object" and
                   (.sourceRegions|length)==.sourceCellCount) |
            {sourceRegions:(.sourceRegions+$expected[0].sourceRegions),tiles:[]} |
            .sourceCellCount=(.sourceRegions|length)' "$index" > "$index.union"
        mv "$index.union" "$index"
    else
        frozen_coverage > "$index"
    fi
    if ! check_coverage "$index" "$state/prior/catalog.json" 2>/dev/null; then
        mv "$index" "$state/await-coverage"
    fi
}
publish_recovered_coverage() {
    [[ -f $state/await-coverage ]] || return 0
    if check_coverage "$state/await-coverage" "$state/prior/catalog.json" 2>/dev/null; then
        if dispatch bands '{}'; then
            rm "$state/await-coverage"
        else
            echo "::warning::Could not request an early scale release. Will retry at the next batch."
        fi
    fi
}
# A round starts without the regions that an earlier one built but could not
# publish yet. Take them from completed runs instead of building them again:
# first those of this producer, then those of any other producer from the last
# three days. Only accept outputs of this exact plan. The plan pins the source
# date, the configuration and the generator code.
# One worker can hold several regions, so check each of them separately.
# The limit leaves room in the hourly API allowance for the publisher.
# Old runs are optional. Cleanup can delete one at any time, so skip what
# cannot be fetched or verified and let the round build those regions.
list_regional() {
    api "actions/workflows/regional.yml/runs?branch=main&event=workflow_dispatch&status=completed&per_page=100" --paginate --slurp
}
reuse_charts() {
    local limit=${1:-300} since run producer item dir path member id status usable stale=' ' count=0
    since=$(date -u -d '3 days ago' +%Y-%m-%dT%H:%M:%SZ)
    retry list_regional |
        jq -r --arg repo "$repo" --arg source "$SOURCE" --arg since "$since" '
            [.[].workflow_runs[] | select(.head_branch=="main" and .head_repository.full_name==$repo and
             .path==".github/workflows/regional.yml" and
             .actor.login=="github-actions[bot]" and .triggering_actor.login=="github-actions[bot]") |
             {id,created:(.created_at//""),source:(.display_title|capture("^Coastal regions from (?<id>[0-9]+)$").id)} |
             select(.source==$source or .created>=$since)] |
            unique_by(.id) | sort_by([.source==$source,.id]) | reverse[] | "\(.id) \(.source)"
        ' > "$state/reuse-runs"
    while read -r run producer; do
        if [[ $stale == *" $producer "* ]]; then continue; fi
        # A condition around these calls would disable errexit inside them,
        # and with it every check in unpack. Collect the status instead.
        set +e
        (set -e; artifacts "$run" > "$state/reuse-artifacts") </dev/null
        status=$?
        set -e
        if ((status)); then echo "::warning::Skipping regional run $run, which is not available"; continue; fi
        jq -c 'to_entries[]|select(.key|startswith("chart-"))|.value' "$state/reuse-artifacts" > "$state/reuse-list"
        while read -r item; do
            # Every region of a producer has the same plan. One look is enough.
            if [[ $stale == *" $producer "* ]]; then break; fi
            if ((limit-- <= 0)); then break 2; fi
            dir=$(mktemp -d "$state/reuse.XXXXXXXX")
            set +e
            (set -e; unpack "$item" "$dir" chart) </dev/null
            status=$?
            set -e
            if ((status)); then
                echo "::warning::Skipping regional output $(jq -c .id <<< "$item"), which cannot be verified"
                rm -rf "$dir" "$state"/unpack.*
                continue
            fi
            for path in "$dir"/worker-*.json; do
                [[ -f $path ]] || continue
                member=${path##*/worker-}
                member=${member%.json}
                if ! jq -e --arg h "$identity" '.plan==$h' "$path" >/dev/null; then
                    if [[ $producer != "$SOURCE" ]]; then stale+="$producer "; fi
                    continue
                fi
                jq -e --arg k "$member" '.job==$k' "$path" >/dev/null || continue
                if jq -e --arg k "$member" '.done[$k]' "$state/scheduled" >/dev/null; then continue; fi
                jq -r '.tiles[].id' "$path" > "$state/reuse-tiles"
                usable=yes
                while read -r id; do
                    if [[ $id == */* || ! -f $dir/$id || -e $inbox/$id ]]; then usable=no; fi
                done < "$state/reuse-tiles"
                if [[ $usable == no ]]; then echo "::warning::Skipping incomplete region $member"; continue; fi
                while read -r id; do
                    mv -- "$dir/$id" "$inbox/"
                done < "$state/reuse-tiles"
                mv -- "$path" "$inbox/"
                echo "$member" >> "$state/waiting"
                update_json "$state/scheduled" --arg k "$member" '.done[$k]=true'
                count=$((count+1))
            done
            rm -r "$dir"
        done < "$state/reuse-list"
    done < "$state/reuse-runs"
    echo "Reused $count regions from earlier rounds"
}
# Forget extracts that only regions built already depend on.
needed_inputs() {
    update_json "$state/scheduled" --slurpfile plan "$plan" '
        .done as $done |
        ([$plan[0].jobs | to_entries[] | select($done[.key] | not) | .value.inputs[]] | unique) as $need |
        .inputs |= map(select(. as $k | $need | index($k)))'
}
# A finished producer delivers nothing more. Treat every extract that it
# neither routed nor reported as failed, so a resume routes it.
unrouted_inputs() {
    jq --slurpfile work "$1" '. as $have |
        . + ([$work[0].inputs[] | select($have["pbf-"+.] == null) | {key:("retry-1-"+.),value:{}}] | from_entries)' "$2"
}
# Setting up a machine and waiting for one take longer than most regions.
# Deal the ready groups, largest first, to a few machines. Each machine then
# works through its hand.
deal() {
    jq -c --argjson machines "$1" '
        . as $groups | length as $n | [range([$machines,$n] | min) as $i |
        [$groups[range($i; $n; $machines)]] |
        {key:.[0].key,members:(map(.members)|add),cells:(map(.cells)|add),artifacts:(map(.artifacts)|add)}]'
}
update_json() {
    local file=$1; shift
    jq "$@" "$file" > "$file.tmp"
    mv "$file.tmp" "$file"
}
available_inputs() {
    jq -s '.[0]+.[1]' "$1" "$2"
}
# Retry in the planner's coverage order. Each active run lists the entire
# original batch, even after some workers have uploaded their routed data.
retry_batch() {
    local attempt=$1 work=$2 listing=$3 recovered=$4 tries=$5
    shift 5
    jq -sc --argjson attempt "$attempt" --argjson slots "${recovery_slots:-8}" --slurpfile work "$work" --slurpfile files "$listing" \
        --slurpfile recovered "$recovered" --slurpfile tries "$tries" '
        ($recovered[0]+$files[0]) as $known |
        [(add//[])[] | select($known["pbf-"+.] == null)] as $busy |
        ([0, $slots-($busy|length)] | max) as $limit |
        [$work[0].inputs[] as $k |
         select($known["retry-1-"+$k] and ($known["pbf-"+$k] | not) and
                (($tries[0][$k]//1)==($attempt-1)) and ($busy|index($k)|not)) | $k][:$limit]
    ' "$@" /dev/null
}
trusted_producers() {
    jq -c --arg repo "$repo" '
        select(.head_branch=="main" and .head_repository.full_name==$repo and
        .path==".github/workflows/coast.yml" and (.event=="push" or .event=="schedule" or .event=="workflow_dispatch"))'
}
# Detached workers start on main, which may have advanced while the
# producer was running. Match its data files without replacing any tools.
producer_config() {
    local revision=$1
    [[ $revision =~ ^[0-9a-f]{40}$ ]]
    git merge-base --is-ancestor "$revision" HEAD
    git restore --source="$revision" -- config
}
# Compare against the producer that built the retry's tools. A retry can
# run on a newer main checkout while that production run is still active.
restore_routed() {
    local parent=$1 key=$2 revision run sha item plan=$PWD/plan.json
    [[ $parent =~ ^[0-9]+$ && $key =~ ^[a-z0-9_-]+$ ]]
    [[ $GITHUB_REPOSITORY == "$repo" && $GITHUB_REF == refs/heads/main ]]
    jq -e --arg k "$key" '.pilot == null and (.sources[$k] | type == "string")' plan.json >/dev/null
    revision=$(retry api "actions/runs/$parent" | trusted_producers | jq -er .head_sha)
    producer_config "$revision"
    api 'actions/workflows/coast.yml/runs?branch=main&status=completed&per_page=10' |
        jq -c '.workflow_runs[]' | trusted_producers |
        jq -r --argjson parent "$parent" 'select(.id < $parent) | [.id,.head_sha] | @tsv' > "$state/runs"
    while read -r run sha; do
        [[ $run =~ ^[0-9]+$ && $sha =~ ^[0-9a-f]{40}$ ]] || continue
        git merge-base --is-ancestor "$sha" "$revision" || continue
        git diff --quiet "$sha" "$revision" -- generator/{routing,model,geometry,plan}.cpp generator/{pipeline,native}.hpp || continue
        artifacts "$run" > "$state/list"
        item=$(jq -c --arg k "pbf-$key" 'select(.plan) | .[$k] // empty' "$state/list")
        [[ -n $item ]] || continue
        unpack "$(jq -c .plan "$state/list")" "$state" plan
        cmp -s plan.json "$state/plan.json" || continue
        # Extract only the planned bins, journal and manifest, never tools.
        MEMBERS=$(jq -c '.jobs | keys' regions.json)
        unpack "$item" "$state/routed" routed "$key" "$state/bins" </dev/null
        (
            cd "$state/routed"
            jq -er '.files | keys[]' "$key.json" | cmp - "$state/bins"
            jq -er --arg k "$key" --slurpfile plan "$plan" '
                select(.url==$plan[0].sources[$k] and (.sha256|test("^[0-9a-f]{64}$"))) |
                select([.revisionSha256, (.files[] | select(.!=null))] | all(test("^[0-9a-f]{64}$"))) |
                (.revisionSha256+"  "+$k+".versions"),
                (.files | to_entries[] | select(.value!=null) | .value+"  "+.key)
            ' "$key.json" | sha256sum --strict --status -c -
        )
        mv "$state/routed" routed
        echo "Verified $key from matching Coastal Europe run $run"
        echo 'restored=true' >> "$GITHUB_OUTPUT"
        return
    done < "$state/runs"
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
    if [[ $1 == producer-config ]]; then
        producer_config "$REVISION"
        exit 0
    fi
    if [[ $1 == restore-routed ]]; then
        restore_routed "$PARENT" "$SOURCE"
        exit 0
    fi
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
    # Most regions need only a few cells of a large extract. Read just those.
    if [[ -n ${GH_TOKEN:-} ]]; then
        if python3 tools/routed-inputs.py regions.json routed; then exit 0; fi
        echo '::warning::Could not read single cells. Downloading the complete extracts instead'
        rm -rf routed
    fi
    while read -r key; do
        item=$(jq -ce --arg k "$key" '.[$k]' <<< "$ROUTED")
        unpack "$item" routed routed "$key" </dev/null
        [[ -s routed/$key.json && -f routed/$key.versions ]] || {
            echo "Incomplete routed input $key" >&2
            exit 1
        }
    done < "$state/inputs"
fi
