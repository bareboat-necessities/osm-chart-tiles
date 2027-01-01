#!/usr/bin/env bash
# Copyright (c) 2026 Mikhail Grushinskiy
set -euo pipefail
members=$(jq -er 'select(type=="array" and length>0 and all(.[];type=="string" and length>0))|.[]' <<< "$MEMBERS")
mapfile -t jobs <<< "$members"
./osea-translate group regions.json cache routed out "${jobs[@]}"
