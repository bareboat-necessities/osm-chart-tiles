#!/bin/bash
# Read-only workers receive the translator built by their plan job.
set -euo pipefail
source tools/ubuntu.sh
chmod +x osea-translate osea-inspect
bash tools/check-native.sh ./osea-translate ./osea-inspect
if ldd ./osea-translate | grep 'not found'; then
    ubuntu_apt update -qq
    gdal=$(apt-cache depends libgdal-dev | awk '/Depends: libgdal[0-9]/ {print $2}')
    ubuntu_apt install -y --no-install-recommends "${gdal:?missing GDAL runtime package}" libcairo2 libxml2
fi
if [[ ${1:-} == bands ]]; then exit 0; fi
jq -e --slurpfile controls config/europe-v1.json \
    --arg translation "$(sha256sum config/translation.json | cut -d' ' -f1)" \
    --arg bindings "$(sha256sum config/bindings.json | cut -d' ' -f1)" '
    .translationSha256 == $translation and .bindingIndex == $bindings and
    .roadMetres == $controls[0].roadMetres and .shoreMetres == $controls[0].shoreMetres
' plan.json >/dev/null
./osea-translate classify </dev/null
echo "OSEA_TRANSLATE=$PWD/osea-translate" >> "$GITHUB_ENV"
