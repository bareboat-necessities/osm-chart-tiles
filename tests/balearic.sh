#!/usr/bin/env bash
# Copyright (c) 2026 Mikhail Grushinskiy
# Check actual label ownership and scale filtering in the read-only PR pilot.
set -euo pipefail
for scale in 100000 250000; do
    "${OSEA_INSPECT:-./osea-inspect}" "$1" --features-only --scale "$scale" --dump |
        jq -se --argjson scale "$scale" '
          [.[] | select(.owner and .type=="LandArea") | .attributes.featureName[0].name] as $names |
          (["Mallorca","Menorca","Eivissa","Formentera","Cabrera"]-$names)==[] and
          ($scale>100000 or ($names|unique|length)>50)' >/dev/null
done
