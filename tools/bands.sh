#!/usr/bin/env bash
# Copyright (c) 2026 Mikhail Grushinskiy
# Build one immutable working snapshot on read-only runners. Only the
# final main-branch job may move the public catalog pointer.
set -euo pipefail
source tools/release.sh
state=$(mktemp -d)
trap 'rm -r "$state"' EXIT
input=band-input/catalog.json
parts=6
coverage_floor() {
    local target=$1
    frozen_coverage > "$target"
    if [[ ${GITHUB_EVENT_NAME:-} == pull_request ]]; then
        preview_coverage "$target" "$input" > "$state/preview.json"
        local pending
        pending=$(jq -n --slurpfile all "$target" --slurpfile preview "$state/preview.json" \
            '$all[0].sourceCellCount-$preview[0].sourceCellCount')
        mv "$state/preview.json" "$target"
        echo "PR preview: $pending newly expected cells await production generation; full publication still requires every expected cell." | tee -a "$GITHUB_STEP_SUMMARY"
    fi
}
case "$1" in
check)
    if [[ $GITHUB_EVENT_NAME == push || $GITHUB_EVENT_NAME == workflow_run ]] &&
        unchanged_bands "$RUNNER_TEMP/osea-receipt"; then
        echo "Already verified this build and source snapshot" | tee -a "$GITHUB_STEP_SUMMARY"
        echo 'verified=yes' >> "$GITHUB_OUTPUT"
    fi
    ;;
compile)
    # Resolve the runtime subset before the development packages install it.
    source tools/ubuntu.sh
    ubuntu_package_manifest ubuntu_runtime_packages > "$state/runtime.sha256"
    bash tools/native-build.sh
    mkdir runtime-debs
    seed_archives "$state/runtime.sha256" "$RUNNER_TEMP/osea-debs" runtime-debs
    ;;
depth-tools)
    source tools/ubuntu.sh
    ubuntu_apt update -qq
    ubuntu_apt install -y --no-install-recommends python3-gdal libarchive-tools
    ;;
plan)
    echo "GitHub API requests left, reset time and hourly allowance: $(quota)"
    mkdir band-input
    if ! open_release "$catalog_tag" read ||
       ! jq -e 'has("catalog.json")' "$state/assets/$catalog_tag" >/dev/null; then
        if [[ $GITHUB_EVENT_NAME == push || $GITHUB_EVENT_NAME == pull_request ]]; then
            echo "Waiting for the first regional snapshot" | tee -a "$GITHUB_STEP_SUMMARY"
            echo 'build=no' >> "$GITHUB_OUTPUT"
            exit 0
        fi
        exit 1
    fi
    retry download_asset "$catalog_tag" catalog.json "$input"
    # A progressive snapshot is eligible as soon as the public footprint
    # is complete. Other regional jobs may still be finishing.
    if [[ $GITHUB_EVENT_NAME != pull_request ]] &&
       jq -e '.progress.complete == false' "$input" >/dev/null; then
        frozen_coverage > "$state/required.json"
        if ! check_coverage "$state/required.json" "$input" 2>/dev/null; then
            echo "Waiting for the remaining coverage" | tee -a "$GITHUB_STEP_SUMMARY"
            echo 'build=no' >> "$GITHUB_OUTPUT"
            exit 0
        fi
    fi
    "$exe" validate "$input"
    sha=$(hash_file "$input")
    matches "$catalog_tag" "$sha.catalog.json" "$sha"
    # Assemble download manifests while checking the live inventory. The
    # read-only runners can then fetch data while installing GDAL.
    lists=()
    for ((i=0; i<parts; ++i)); do
        "$exe" band-inputs "$input" "$i" "$parts" > "band-input/downloads-$i" &
        lists+=("$!")
    done
    chart_product
    coverage_floor "$state/frozen.json"
    check_coverage "$state/frozen.json" "$input"
    for pid in "${lists[@]}"; do wait "$pid"; done
    echo '{}' > band-input/reuse.json
    if open_release "$catalog_tag" read &&
        jq -e 'has("catalog.json")' "$state/assets/$catalog_tag" >/dev/null; then
        publication_baseline "$input"
        # Workers need only send new packs. The writer checks the remote
        # inventory again before installing the catalog.
        if verify_inventory "$state/live"; then
            cp "$state/active.json" band-input/live.json
            jq '.assets' "$state/active.json" > band-input/reuse.json
        fi
    fi
    echo 'build=yes' >> "$GITHUB_OUTPUT"
    echo "parts=$(jq -cn --argjson parts "$parts" '[range($parts)]')" >> "$GITHUB_OUTPUT"
    echo "Frozen source $sha" | tee -a "$GITHUB_STEP_SUMMARY"
    ;;
part)
    bash tools/native-runtime.sh bands &
    runtime=$!
    # Overlap the independent inputs and report time from the start of this job.
    export -f fetch hash_file
    xargs -r -n3 -P16 bash -euc 'fetch "$1" "band-input/$2" "$3" 134217728' _ < "band-input/downloads-$2" &
    packs=$!
    geography cache &
    names=$!
    surface cache broad
    echo "Shoreline ready at ${SECONDS}s"
    wait "$names"
    echo "Geography ready at ${SECONDS}s"
    wait "$runtime"
    wait "$packs"
    echo "All inputs ready at ${SECONDS}s"
    # Runtime setup runs in the background. Set the data path here, leaving
    # the default search path intact when packages were installed instead.
    if [[ -s runtime/proj.db ]]; then export PROJ_DATA="$PWD/runtime"; fi
    "$exe" bands band-input cache result 4 "$2" "$parts"
    jq -r --slurpfile live band-input/reuse.json '
        .assets | to_entries[] | select(.value == $live[0][.key]) | .key
    ' result/catalog.json > "$state/reused"
    while read -r key; do rm "result/$key"; done < "$state/reused"
    echo "Verified $(wc -l < "$state/reused") existing immutable files"
    ;;
compare|publish)
    chart_product
    indexes=()
    for ((i=0; i<parts; ++i)); do indexes+=("results/band-$i/catalog.json"); done
    "$exe" join-bands "$input" charts "${indexes[@]}"
    next=charts/catalog.json
    # Fail before moving any production pointer if the source disappears
    # or changes. The pinned converter rejects every other source file.
    fetch https://download.pangaea.de/dataset/972152/files/HE622_MBES_TiefeRinne_2m.tif \
        "$state/HE622.tif" 3979daa7f27f9d303a8cd4aa368c78e7f90c291a8584ba2993740a72639bfea2 4538912
    fetch https://download.pangaea.de/dataset/972153/files/HE622_MBES_Sylt_50cm.tif \
        "$state/Sylt.tif" ce7afa55fb21ad10c131efb714e574ac2b8725939af57c465df1c9c7ec90458c 56227292
    chmod +x ./osea-helgoland
    mode=--attach
    if [[ $1 == compare && ${GITHUB_EVENT_NAME:-} == pull_request ]]; then mode=--preview; fi
    ./osea-helgoland "$state/HE622.tif" "$mode" "$next" "$state/Sylt.tif"
    # Preserve the exact survey-only build for comparison with a live
    # catalog whose geographic snapshot predates the model supplements.
    if [[ $1 == compare ]]; then cp "$next" "$state/surveys.json"; fi
    chmod +x ./osea-bathymetry
    # A progressive PR preview may still be waiting for HE622 source cells.
    # Keep that comparison geography-only until the converter attaches surveys.
    if [[ $mode == --preview ]] && jq -e '.progress.complete == false and (has("hydrography") | not)' "$next" >/dev/null; then
        echo "Deferring model supplements until HE622 coverage is available"
    else
        /usr/bin/python3 tools/bathymetry.py europe "$next"
    fi
    python3 tools/check-depth.py europe "$next" --files
    public_assets "$next"
    coverage_floor "$state/frozen.json"
    check_bands "$state/frozen.json" "$next"
    python3 tools/depth-sizes.py "$next"
    total=$(client_bytes "$next" charts)
    echo "Client catalog: $(stat -c%s charts/charts.json.zst) bytes. With every chart, depth and index file: $total bytes" |
        tee -a "$GITHUB_STEP_SUMMARY"
    jq -r '[.releases[]|to_entries[]]|group_by(.key|split(".")[1])[] |
        "\(.[0].key|split(".")[1]): \(length) files, \(map(.value.bytes)|add) bytes"' "$state/client.json" |
        tee -a "$GITHUB_STEP_SUMMARY"
    if ((total > 1000000000)); then
        echo "::error::European OSEA download exceeds 1 GB"
        exit 1
    fi
    echo "Combined catalog $(hash_file "$next")" | tee -a "$GITHUB_STEP_SUMMARY"
    jq -r '.assets as $a | .tiles | group_by($a[.pack].band)[] |
        "Group \($a[.[0].pack].band) · \(length) slices · \(map(.features|length)|add) views · \(map(.length)|add) bytes"' "$next" |
        tee -a "$GITHUB_STEP_SUMMARY"
    bash tools/coverage-report.sh "$next" | python3 tools/depth-report.py europe "$next" > charts/validation.json
    {
        echo "### Public v7 validation"
        echo '```json'
        jq 'del(.bathymetry.priorityAreaCells,.bathymetry.sourceTileCounts)' charts/validation.json
        echo '```'
    } | tee -a "$GITHUB_STEP_SUMMARY"
    if [[ $1 == compare ]]; then
        compare_bands band-input/live.json "$next" "$state/surveys.json" | tee -a "$GITHUB_STEP_SUMMARY"
        exit 0
    fi
    [[ $GITHUB_REPOSITORY == "$repo" && $GITHUB_REF == refs/heads/main && $GITHUB_EVENT_NAME != pull_request ]]
    require_current_input "$input"
    open_release "$catalog_tag" create
    publication_baseline "$input"
    check_bands "$state/active.json" "$next"
    python3 tools/check-depth.py europe "$next" --coverage-floor "$state/active.json"
    shopt -s nullglob
    for file in results/band-*/*.{pack,names,waterways}; do mv "$file" charts/; done
    # Keep the failing phase visible without tracing credentials or URLs.
    set -E
    trap 'echo "Publication failed at ${BASH_SOURCE[0]}:$LINENO in ${FUNCNAME[0]:-main} (exit $?)" >&2' ERR
    publish_snapshot charts "$input" | tee -a "$GITHUB_STEP_SUMMARY"
    printf '%s %s %s\n' "$GITHUB_SHA" "$(hash_file "$input")" "$(hash_file "$next")" > "$RUNNER_TEMP/osea-receipt"
    ;;
*) exit 2 ;;
esac
