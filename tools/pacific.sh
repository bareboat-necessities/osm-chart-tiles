#!/usr/bin/env bash
# Copyright (c) 2026 Mikhail Grushinskiy
# Independent country snapshots. Only complete, verified catalogs can be published.
set -euo pipefail
case "$1" in australia|japan) export OSEA_MARKET=$1 ;; *) exit 2 ;; esac
export OSEA_CONFIG=$(mktemp -d)
state=$(mktemp -d)
trap 'rm -rf "$state" "$OSEA_CONFIG"' EXIT
mkdir -p "$OSEA_CONFIG"
cp config/{basemap,bindings,geography,translation}.json config/"$1"/*.json "$OSEA_CONFIG/"
cp "$OSEA_CONFIG/controls.json" "$OSEA_CONFIG/europe.json"
source tools/release.sh
case "$2" in
    plan)
        env -u GITHUB_OUTPUT "$exe" plan plan.json regions.json
        # Take the day whose extracts are all in the private cache.
        python3 tools/extract-cache.py pin plan.json
        jq -e --slurpfile grid "$config/coverage.json" '
          ([.jobs[].cells[][0]]|sort) ==
          ([$grid[0]|to_entries[]|(.key|tonumber) as $y|.value[]|
             range(.[0];.[1]+1) as $x|[$x,$y]]|sort)' plan.json >/dev/null
        jq -r '"sources=\(.sources|keys|tojson)",
          "workers=\(.jobs|to_entries|map({job:.key,inputs:(.value.inputs|join("|"))})|tojson)"' plan.json >> "$GITHUB_OUTPUT"
        ;;
    download)
        python3 tools/extract-cache.py fetch plan.json "$3" input.osm.pbf
        ;;
    route)
        "$exe" route plan.json "$3" input.osm.pbf routed
        ;;
    retries)
        # List the extracts in SOURCES whose download failed on attempt $3, so
        # they can move to fresh runners. When a routed output and a failure
        # marker both exist, the newer upload wins: a rerun's output replaces
        # its earlier failure, and a failure after the plan was regenerated is
        # not hidden by an older output. A source with neither is never a
        # success. Read this run's own repository, which may be a fork.
        [[ $GITHUB_RUN_ID =~ ^[0-9]+$ && $3 =~ ^[0-9]+$ ]]
        [[ $GITHUB_REPOSITORY =~ ^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$ ]]
        listed() {
            gh api "repos/$GITHUB_REPOSITORY/actions/runs/$GITHUB_RUN_ID/artifacts?per_page=100" --paginate --slurp |
                jq -ce --arg country "$1" --arg n "$2" --argjson inputs "$SOURCES" '
                    [.[].artifacts[] | select(.expired == false)] | group_by(.name) |
                    map({key: .[0].name, value: (map(.created_at) | max)}) | from_entries as $at |
                    [$inputs[] as $k | $at[$country+"-pbf-"+$k] as $routed |
                    $at[$country+"-retry-"+$n+"-"+$k] as $failed |
                    if $failed != null and ($routed == null or $failed > $routed) then $k
                    elif $routed != null then empty
                    else error("Missing route result for "+$k+" on attempt "+$n) end] | unique'
        }
        # Allow for a lag between artifact upload and API visibility.
        list=$(retry listed "$1" "$3")
        echo "retry=$list" >> "$GITHUB_OUTPUT"
        ;;
    build)
        bash tools/sources.sh surface cache
        "$exe" build plan.json "$3" cache routed out 4
        ;;
    candidate|publish)
        if [[ $2 == publish ]]; then
            [[ $GITHUB_REPOSITORY == "$repo" && $GITHUB_REF == refs/heads/main && $GITHUB_EVENT_NAME != pull_request ]]
        fi
        bash tools/sources.sh surface cache
        bash tools/sources.sh geography cache
        mapfile -t jobs < <(jq -r '.jobs|keys[]' plan.json)
        "$exe" batch plan.json out working - "${jobs[@]}"
        "$exe" validate working/catalog.json
        "$exe" bands working cache charts 4
        next=charts/catalog.json
        args=()
        if [[ ${OSEA_REFRESH_BATHYMETRY:-false} == true ]]; then args+=(--refresh); fi
        /usr/bin/python3 tools/bathymetry.py "$market" "$next" "${args[@]}"
        python3 tools/check-depth.py "$market" "$next" --files
        ./public-inspect "$next" --verify
        frozen_coverage > "$state/frozen"
        check_bands "$state/frozen" "$next"
        jq -e --slurpfile floor "$state/frozen" '
            .progress.complete and .progress.pending==[] and
            .sourceCellCount==$floor[0].sourceCellCount and
            all(.coverageEvidence[];has("missingReferences"))' "$next" >/dev/null
        total=$(client_bytes "$next" charts)
        echo "Client catalog and every chart, depth and index file: $total bytes" | tee -a "$GITHUB_STEP_SUMMARY"
        if ((total >= 200000000)); then
            echo "::warning::Combined OSEA download exceeds the 200 MB engineering target"
        fi
        ((total <= 900000000))
        bash tools/coverage-report.sh "$next" | python3 tools/depth-report.py "$market" "$next" > validation.json
        if [[ $2 == candidate ]]; then exit 0; fi
        chart_product
        open_release "$catalog_tag" create
        publication_baseline working/catalog.json
        check_bands "$state/active.json" "$next"
        python3 tools/check-depth.py "$market" "$next" --coverage-floor "$state/active.json"
        # The workflow serializes both scheduled runs and retries. A retry
        # may own older artifacts even after acquiring the writer slot.
        check_country_dates "$state/active.json" "$next"
        publish_snapshot charts
        ;;
    *) exit 2 ;;
esac
