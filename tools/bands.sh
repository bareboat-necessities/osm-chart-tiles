#!/usr/bin/env bash
# Build one immutable working snapshot on read-only runners. Only the
# final main-branch job may move the public catalog pointer.
set -euo pipefail
source tools/release.sh
state=$(mktemp -d)
trap 'rm -r "$state"' EXIT
input=band-input/catalog.json
parts=4
case "$1" in
plan)
    mkdir band-input
    open_release "$catalog_tag" read
    retry download_asset "$catalog_tag" catalog.json "$input"
    "$exe" validate "$input"
    sha=$(hash_file "$input")
    matches "$catalog_tag" "$sha.catalog.json" "$sha"
    chart_product
    frozen_coverage > "$state/frozen.json"
    check_coverage "$state/frozen.json" "$input"
    echo '{}' > band-input/reuse.json
    if open_release "$catalog_tag" read &&
        jq -e 'has("catalog.json")' "$state/assets/$catalog_tag" >/dev/null; then
        publication_baseline "$input"
        # Workers need only send new packs. The writer checks the remote
        # inventory again before installing the catalog.
        if verify_inventory "$state/live"; then
            jq '.assets' "$state/active.json" > band-input/reuse.json
            if [[ $GITHUB_EVENT_NAME != pull_request && $GITHUB_EVENT_NAME != workflow_dispatch ]] &&
                published_bands "$sha" "$state/active.json" "$state/frozen.json" "$RUNNER_TEMP/osea-receipt"; then
                echo "Already verified this build and source snapshot" | tee -a "$GITHUB_STEP_SUMMARY"
                echo 'build=no' >> "$GITHUB_OUTPUT"
                exit 0
            fi
        fi
    fi
    echo 'build=yes' >> "$GITHUB_OUTPUT"
    echo "Frozen source $sha" | tee -a "$GITHUB_STEP_SUMMARY"
    ;;
part)
    "$exe" band-inputs "$input" "$2" "$parts" > "$state/downloads"
    # Overlap source downloads with the independent shoreline and label inputs.
    export -f fetch hash_file
    xargs -r -n3 -P6 bash -euc 'fetch "$1" "band-input/$2" "$3" 134217728' _ < "$state/downloads" &
    packs=$!
    geography cache &
    names=$!
    surface cache broad
    wait "$names"
    wait "$packs"
    "$exe" bands band-input cache result 4 "$2" "$parts"
    jq -r --slurpfile live band-input/reuse.json '
        .assets | to_entries[] | select(.value == $live[0][.key]) | .key
    ' result/catalog.json > "$state/reused"
    while read -r key; do rm "result/$key"; done < "$state/reused"
    echo "Verified $(wc -l < "$state/reused") existing immutable packs"
    ;;
compare|publish)
    chart_product
    indexes=()
    for ((i=0; i<parts; ++i)); do indexes+=("results/band-$i/catalog.json"); done
    "$exe" join-bands "$input" charts "${indexes[@]}"
    next=charts/catalog.json
    frozen_coverage > "$state/frozen.json"
    check_bands "$state/frozen.json" "$next"
    echo "Combined catalog $(hash_file "$next")" | tee -a "$GITHUB_STEP_SUMMARY"
    jq -r '.assets as $a | .tiles | group_by($a[.pack].band)[] |
        "Group \($a[.[0].pack].band) · \(length) slices · \(map(.features|length)|add) views · \(map(.length)|add) bytes"' "$next" |
        tee -a "$GITHUB_STEP_SUMMARY"
    if [[ $1 == compare ]]; then exit 0; fi
    [[ $GITHUB_REPOSITORY == "$repo" && $GITHUB_REF == refs/heads/main && $GITHUB_EVENT_NAME != pull_request ]]
    open_release "$catalog_tag" create
    publication_baseline "$input"
    check_bands "$state/active.json" "$next"
    shopt -s nullglob
    for file in results/band-*/*.pack; do mv "$file" charts/; done
    publish_snapshot charts | tee -a "$GITHUB_STEP_SUMMARY"
    printf '%s %s %s\n' "$GITHUB_SHA" "$(hash_file "$input")" "$(hash_file "$next")" > "$RUNNER_TEMP/osea-receipt"
    ;;
*) exit 2 ;;
esac
