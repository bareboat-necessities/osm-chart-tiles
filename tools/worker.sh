#!/usr/bin/env bash
set -euo pipefail
exe=${OSEA_TRANSLATE:-./osea-translate}
jobs=("$REGION")
if [[ -n ${MEMBERS:-} && $MEMBERS != null ]]; then
    members=$(jq -er 'select(type=="array" and length>0 and all(.[];type=="string" and length>0))|.[]' <<< "$MEMBERS")
    mapfile -t jobs <<< "$members"
fi
if [[ ! -f regions.json ]]; then
    # Already-running producers supplied a single-region worker binary.
    jq --slurpfile coast config/coast-grid-v1.json -cS -f tools/regions.jq plan.json > regions.json
    for job in "${jobs[@]}"; do
        "$exe" build regions.json "$job" cache routed out 4
    done
else
    "$exe" group regions.json cache routed out "${jobs[@]}"
fi
