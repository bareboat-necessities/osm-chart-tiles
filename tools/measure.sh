#!/usr/bin/env bash
# Copyright (c) 2026 Mikhail Grushinskiy
set -euo pipefail
# Separate reader process for independent RSS. Cold is advisory on Linux.
exe=${OSEA_TRANSLATE:-./osea-translate}
reader=${OSEA_INSPECT:-./osea-inspect}
stats=$("$exe" measure "$1" "$2/catalog.json")
for scale in 0 6000 50000 500000 3000000; do
    reads=$("$reader" "$2/catalog.json" --scale "$scale" --repeat 6 2>&1 >/dev/null)
    stats=$(jq -sc --argjson result "$stats" --arg scale "$scale" '
        . as $reads | $result | .queries[$scale]=($reads[0]+{
        warmMedianMs:($reads[1:]|map(.ms)|sort|.[2]),peakKiB:($reads|map(.peakKiB)|max)})' <<< "$reads")
done
jq '.readerPeakKiB=(.queries|map(.peakKiB)|max)' <<< "$stats"
