#!/usr/bin/env bash
# Copyright (c) 2026 Mikhail Grushinskiy
# Only consume earlier production workers on main. Cache misses are normal.
set -euo pipefail
repo="repos/$GITHUB_REPOSITORY"
version=$( {
    git rev-parse "$REVISION:generator" "$REVISION:src" "$REVISION:include" \
        "$REVISION:config" "$REVISION:CMakeLists.txt"
    # A clean run of Coastal Europe has its own digest here.
    jq -r '.generatorSha256//empty' plan.json
    # Workers normally bring the libraries of the compiler with them.
    if [[ -s runtime/packages ]]; then
        cat runtime/packages
    else
        dpkg-query -W 'libgeos*' 'libgdal*' 'libzstd*'
    fi
} | sha256sum | cut -d' ' -f1)
echo "OSEA_CELL_VERSION=$version" >> "$GITHUB_ENV"
gh api -X GET "$repo/actions/artifacts" -f name="$CELL_ARTIFACT" -F per_page=20 \
    --jq '.artifacts[] | select(.expired == false and .workflow_run.head_branch == "main") | .workflow_run.id' > candidates
while read -r run; do
    [[ "$run" != "$GITHUB_RUN_ID" ]] || continue
    if gh api "$repo/actions/runs/$run" | jq -e --arg repo "$GITHUB_REPOSITORY" --arg path "$PRODUCER" '
        .head_repository.full_name == $repo and .head_branch == "main" and
        .path == $path and (.event == "schedule" or .event == "push" or .event == "workflow_dispatch")
    ' >/dev/null; then
        echo "run=$run" >> "$GITHUB_OUTPUT"
        break
    fi
done < candidates
