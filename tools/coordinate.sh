#!/usr/bin/env bash
# A single trusted coordinator consumes data only. Run from repository root.
set -euo pipefail
source tools/actions.sh
[[ $GITHUB_REPOSITORY == "$repo" && $GITHUB_REF == refs/heads/main && $SOURCE =~ ^[0-9]+$ ]]
api "actions/runs/$SOURCE" |
    jq -e --arg repo "$repo" '.head_branch=="main" and .head_repository.full_name==$repo and
        .path==".github/workflows/coast.yml" and (.event=="push" or .event=="schedule" or .event=="workflow_dispatch")' >/dev/null
state=$(mktemp -d)
trap 'rm -r "$state"' EXIT
inbox=$state/inbox
mkdir -p "$inbox" "$state/active" "$state/retry"
plan=$inbox/regions.json
listing=$state/listing
artifacts "$SOURCE" > "$listing"
unpack "$(jq -ce .plan "$listing")" "$inbox" plan
"$exe" regions "$inbox/plan.json" "$plan"
identity=$(hash_file "$plan")
baseline
"$exe" remaining "$plan" "$state/prior/catalog.json" > "$state/scheduled"
jq -r '"Missing tiles: \(.missingTiles) in \(.gaps|length) regions. Pending inputs: \(.inputs|length)."' "$state/scheduled" | tee -a "$GITHUB_STEP_SUMMARY"
echo '{}' > "$state/recovered"
echo '{}' > "$state/attempts"
touch "$state/waiting"
failed=0
complete() { [[ $(api "actions/runs/$1" --jq .status) == completed ]]; }
update_json() {
    local file=$1; shift
    jq "$@" "$file" > "$file.tmp"
    mv "$file.tmp" "$file"
}
collect_retries() {
    local f run
    for f in "$state"/retry/*; do
        run=${f##*/}
        # A retry group may spend several minutes downloading its largest
        # input. Use verified smaller outputs as soon as they are available.
        local finished=no
        if complete "$run"; then finished=yes; fi
        artifacts "$run" > "$state/retry-artifacts"
        update_json "$state/recovered" --slurpfile files "$state/retry-artifacts" \
            '.+($files[0]|with_entries(select(.key|startswith("pbf-"))))'
        if [[ $finished == yes ]]; then rm "$f"; fi
    done
}
recover() {
    # Retry early without waiting for the slowest PBF on a different runner.
    local run requested attempt available busy
    collect_retries
    busy=$(jq -sc 'add//[]' "$state"/retry/* /dev/null)
    available=$((8-$(jq length <<< "$busy")))
    if (( available <= 0 )); then return; fi
    for attempt in 2 3; do
        requested=$(jq -c --argjson busy "$busy" --argjson limit "$available" --argjson attempt "$attempt" \
            --slurpfile recovered "$state/recovered" --slurpfile tries "$state/attempts" --slurpfile files "$listing" '
            [.sources|keys[] as $k |select($files[0]["retry-1-"+$k] and
            ($files[0]["pbf-"+$k] // $recovered[0]["pbf-"+$k] | not) and
            (($tries[0][$k]//1)==($attempt-1)) and ($busy|index($k)|not))|$k][:$limit]' "$plan")
        if [[ $requested == '[]' ]]; then continue; fi
        run=$(dispatch route "$(jq -cn --arg id "$SOURCE" --arg list "$requested" --arg n "$attempt" '{parent:$id,sources:$list,attempt:$n}')")
        echo "$requested" > "$state/retry/$run"
        update_json "$state/attempts" --argjson keys "$requested" --argjson n "$attempt" '.+($keys|map({key:.,value:$n})|from_entries)'
        break
    done
}
collect() {
    local f run item key
    for f in "$state"/active/*; do
        run=${f##*/}
        local finished=no
        if complete "$run"; then finished=yes; fi
        artifacts "$run" > "$state/charts"
        while read -r key; do
            item=$(jq -cr --arg key "chart-$key" '.[$key]//empty' "$state/charts")
            if [[ -z $item ]]; then
                if [[ $finished == yes ]]; then
                    echo "::error::Missing $key in regional run $run"
                    failed=1
                fi
                continue
            fi
            unpack "$item" "$inbox" chart
            while read -r member; do
                [[ -f $inbox/worker-$member.json ]]
                echo "$member" >> "$state/waiting"
            done < <(jq -r --arg k "$key" '.[]|select(.key==$k)|.members[]' "$f")
            update_json "$f" --arg k "$key" 'map(select(.key!=$k))'
        done < <(jq -r '.[].key' "$f")
        if [[ $finished == yes || $(jq length "$f") == 0 ]]; then rm "$f"; fi
    done
}
launch() {
    local used matrix run
    used=$(jq -s 'map(length)|add//0' "$state"/active/* /dev/null)
    available_inputs "$state/recovered" "$listing" > "$state/available"
    matrix=$("$exe" ready "$plan" "$state/available" "$state/scheduled" "$((32-used))")
    if [[ $matrix != '[]' ]]; then
        run=$(dispatch regional "$(jq -cn --arg src "$SOURCE" --arg rev "$GITHUB_SHA" --arg work "$matrix" '{source:$src,revision:$rev,workers:$work}')")
        echo "$matrix" > "$state/active/$run"
        update_json "$state/scheduled" --argjson m "$matrix" '.done+=([$m[].members[]|{key:.,value:true}]|from_entries)'
    fi
    if jq -e '."chart-offshore"' "$listing" >/dev/null && ! jq -e .done.offshore "$state/scheduled" >/dev/null; then
        unpack "$(jq -c '."chart-offshore"' "$listing")" "$inbox" chart
        echo offshore >> "$state/waiting"
        update_json "$state/scheduled" '.done.offshore=true'
    fi
}
preview() {
    local dir=$1 key tag
    # Fetch only the packs intersecting the validation cameras.
    while read -r key; do
        if [[ ! -f $dir/$key ]]; then
            tag=$(jq -r --arg k "$key" '.assets[$k].url | split("/")[-2]' "$dir/catalog.json")
            retry download_asset "$tag" "$key" "$dir/$key"
        fi
    done < <(jq -r --slurpfile views config/europe-v1.json '
        [$views[0].regions[].view] as $views |
        [.tiles[] | .bounds as $b | select(any($views[];
        .[0]<$b[2] and .[2]>$b[0] and .[1]<$b[3] and .[3]>$b[1]))|.pack]|unique[]' "$dir/catalog.json")
    "$exe" preview "$dir/catalog.json" "$dir/preview.png" controls
    "$exe" seal "$dir" preview.png
}
drain() {
    local dir first second key
    local -a jobs keep
    mapfile -t jobs < "$state/waiting"
    while (( ${#jobs[@]} )); do
        dir=$(mktemp -d "$state/product.XXXXXXXX")
        if "$exe" batch "$plan" "$inbox" "$dir" "$state/prior" "${jobs[@]}" > "$state/stats" 2> "$state/errors"; then
            if jq -e '.progress.complete' "$dir/catalog.json" >/dev/null; then preview "$dir"; fi
            promote "$dir"
            cat "$state/stats" | tee -a "$GITHUB_STEP_SUMMARY"
            printf '%s\n' "${jobs[@]}" > "$state/processed"
            grep -Fvx -f "$state/processed" "$state/waiting" > "$state/rest" || [[ $? == 1 ]]
            mv "$state/rest" "$state/waiting"
            for key in "${jobs[@]}"; do
                local manifest=$inbox/worker-$key.json
                if [[ $key == offshore ]]; then manifest=$inbox/offshore.region.json; fi
                jq -r '.tiles[].id' "$manifest" | while read -r id; do rm "$inbox/$id"; done
                rm "$manifest"
            done
            rm -r "$dir"
            break
        fi
        cat "$state/errors" >&2
        rm -r "$dir"
        read -r first second < <(awk '/^osea-translate: surface seam /{print $4,$5;exit}' "$state/errors")
        keep=()
        for key in "${jobs[@]}"; do
            if [[ $key != "${first#coast-}" && $key != "${second#coast-}" ]]; then keep+=("$key"); fi
        done
        (( ${#keep[@]} < ${#jobs[@]} ))
        jobs=("${keep[@]}")
    done
}
shopt -s nullglob
end=$((SECONDS+330*60))
last=no
while (( SECONDS < end )); do
    before=$(wc -l < "$state/waiting")
    recover
    collect
    launch
    if (( $(wc -l < "$state/waiting") > before )); then drain; fi
    if jq -e --arg h "$identity" '.progress.planSha256==$h and .progress.complete' "$state/prior/catalog.json" >/dev/null; then
        echo 'All European regions verified'
        exit "$failed"
    fi
    active=("$state"/active/* "$state"/retry/*)
    echo "Scheduled $(jq '.done|length' "$state/scheduled") regions. Active runs ${#active[@]}. Held $(wc -l < "$state/waiting")."
    if (( ${#active[@]} == 0 )) && { jq -e '."routing-finished"' "$listing" >/dev/null || complete "$SOURCE"; }; then
        if [[ $last == yes ]]; then break; fi
        last=yes
    else
        last=no
    fi
    sleep 25
    artifacts "$SOURCE" > "$listing"
done
# The deadline can expire after the last sleep and producer refresh.
# Include late uploads from both the producer and any outstanding retries.
collect_retries
available_inputs "$state/recovered" "$listing" > "$state/available"
jq --slurpfile work "$state/scheduled" '.sources |= with_entries(select(.key as $k | $work[0].inputs | index($k)))' "$plan" > "$state/requested"
missing_inputs "$state/requested" "$state/available"
jq -n --slurpfile jobs "$plan" --slurpfile current "$state/prior/catalog.json" --arg h "$identity" '
    ([$jobs[0].jobs|keys[]|"coast-"+.]+["offshore"])-[$current[0].sources|to_entries[]|select(.value.planSha256==$h)|.key]' |
    tee -a "$GITHUB_STEP_SUMMARY"
echo "::error::Unbuilt or failed regions. Resume with source run $SOURCE"
exit 1
