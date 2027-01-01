#!/usr/bin/env bash
# Copyright (c) 2026 Mikhail Grushinskiy
# Run a step of tools/extract-cache.py for every market in plans/.
set -euo pipefail
# A gap in one market must not keep the others from recording their day.
each() {
    local plan status=0
    for plan in plans/*.json; do
        OSEA_MARKET=$(basename "$plan" .json) python3 tools/extract-cache.py "$1" "$plan" || status=1
    done
    return "$status"
}
case "$1" in
missing)
    groups=$(each missing)
    groups=$(jq -cs add <<< "$groups")
    echo "Missing extracts: $groups"
    echo "groups=$groups" >> "$GITHUB_OUTPUT"
    ;;
finish) each finish ;;
*) echo 'Expected missing or finish' >&2; exit 1 ;;
esac
