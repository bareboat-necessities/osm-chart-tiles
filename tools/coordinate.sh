#!/usr/bin/env bash
# Copyright (c) 2026 Mikhail Grushinskiy
# A single trusted coordinator consumes data only. Run from repository root.
set -euo pipefail
source tools/actions.sh
[[ $GITHUB_REPOSITORY == "$repo" && $GITHUB_REF == refs/heads/main && $SOURCE =~ ^[0-9]+$ ]]
api "actions/runs/$SOURCE" | trusted_producers | jq -se 'length == 1' >/dev/null
state=$(mktemp -d)
trap 'rm -r "$state"' EXIT
inbox=$state/inbox
mkdir -p "$inbox" "$state/active" "$state/retry"
plan=$inbox/regions.json
listing=$state/listing
list_inputs() {
    artifacts "$SOURCE" > "$state/own"
    if [[ -s $state/routes ]]; then
        jq -s '.[0]+.[1]' "$state/routes" "$state/own" > "$listing"
    else
        cp "$state/own" "$listing"
    fi
}
list_inputs
unpack "$(jq -ce .plan "$listing")" "$inbox" plan
if [[ -s $inbox/routes.json ]]; then
    present_routes "$inbox/routes.json" > "$state/routes"
    list_inputs
fi
"$exe" regions "$inbox/plan.json" "$plan"
identity=$(hash_file "$plan")
baseline
prior=-
catalog=-
if [[ -s $state/catalog.json ]]; then
    prior=$state/prior
    catalog=$prior/catalog.json
fi
watch_public_coverage
"$exe" remaining "$plan" "$catalog" > "$state/scheduled"
jq -r '"Missing tiles: \(.missingTiles) in \(.gaps|length) regions. Pending inputs: \(.inputs|length)."' "$state/scheduled" | tee -a "$GITHUB_STEP_SUMMARY"
echo '{}' > "$state/recovered"
echo '{}' > "$state/attempts"
touch "$state/waiting"
failed=0
complete() { [[ $(api "actions/runs/$1" --jq .status) == completed ]]; }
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
    local run requested attempt
    collect_retries
    cp "$listing" "$state/reported"
    if [[ $delivered == yes ]]; then unrouted_inputs "$state/scheduled" "$listing" > "$state/reported"; fi
    for attempt in 2 3; do
        requested=$(retry_batch "$attempt" "$state/scheduled" "$state/reported" "$state/recovered" \
            "$state/attempts" "$state"/retry/*)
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
    local free members matrix='[]' run
    # GitHub starts about twenty jobs at once for all repositories of the
    # account. More workers would only wait.
    free=$((16-$(jq -s 'map(length)|add//0' "$state"/active/* /dev/null)))
    available_inputs "$state/recovered" "$listing" > "$state/available"
    # A dispatch holds at most 65,535 characters.
    for members in 48 24 12 6 3; do
        if (( free <= 0 )); then break; fi
        matrix=$("$exe" ready "$plan" "$state/available" "$state/scheduled" "$free" "$members")
        if (( ${#matrix} <= 48000 )); then break; fi
    done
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
    done < <(jq -r --slurpfile views config/europe.json '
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
    # Hold every region with a mismatched neighbour in one pass. Repeating
    # the complete batch for each pair can take longer than building regions.
    "$exe" compatible "$plan" "$inbox" "$prior" "${jobs[@]}" > "$state/compatible"
    mapfile -t jobs < "$state/compatible"
    while (( ${#jobs[@]} )); do
        dir=$(mktemp -d "$state/product.XXXXXXXX")
        if "$exe" batch "$plan" "$inbox" "$dir" "$prior" "${jobs[@]}" > "$state/stats" 2> "$state/errors"; then
            if jq -e '.progress.complete' "$dir/catalog.json" >/dev/null; then preview "$dir"; fi
            promote "$dir"
            prior=$state/prior
            publish_recovered_coverage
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
reuse_charts
needed_inputs
# A resume starts after its producer. Read the final list of extracts.
delivered=no
recovery_slots=8
if complete "$SOURCE"; then
    delivered=yes
    recovery_slots=16
    list_inputs
fi
if [[ -s $state/waiting ]]; then drain; fi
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
    list_inputs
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
