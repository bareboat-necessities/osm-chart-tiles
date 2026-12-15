#!/bin/bash
# Read-only workers receive the translator built by their plan job.
set -euo pipefail
chmod +x osea-translate osea-inspect
bash tools/check-native.sh ./osea-translate ./osea-inspect
if ldd ./osea-translate | grep 'not found'; then
    sudo apt-get update -qq
    gdal=$(apt-cache depends libgdal-dev | awk '/Depends: libgdal[0-9]/ {print $2}')
    sudo apt-get install -y --no-install-recommends "${gdal:?missing GDAL runtime package}" libcairo2 libxml2
fi
if [[ -f plan.json ]] && ! jq -e 'has("translationSha256")' plan.json >/dev/null; then
    # A running policy-3 producer shipped just its binary. Use its matching
    # tables and 50 m footprint cutoff even when dispatched from newer main.
    source tools/sources.sh
    previous=https://raw.githubusercontent.com/bareboat-necessities/osm-chart-tiles/ef6daba51ddf54259c4611eae3236513fb036153/config
    mkdir -p prior-config
    cp config/*.json prior-config/
    while read -r hash file; do
        fetch "$previous/$file" "prior-config/$file.pinned" "$hash"
        mv "prior-config/$file.pinned" "prior-config/$file"
    done <<'POLICY'
d1435c2b507776363e6e5d349045967745d6256648f62898c9d47769817ab8e9 translation.json
03ebaca6138af300a1d1f6ee4f6f0462f6f7e3c2af20f24d7fd0a8e709ee7a94 bindings.json
37bba59ba0e766e2e8a2a691ecdaf6a3a408d1c9b3dc0cde1bc4913d7e246b33 europe-v1.json
POLICY
    export OSEA_CONFIG="$PWD/prior-config"
    echo "OSEA_CONFIG=$OSEA_CONFIG" >> "$GITHUB_ENV"
fi
./osea-translate classify </dev/null
echo "OSEA_TRANSLATE=$PWD/osea-translate" >> "$GITHUB_ENV"
