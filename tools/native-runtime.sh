#!/bin/bash
# Read-only workers receive the translator built by their plan job.
set -euo pipefail
chmod +x osea-translate osea-inspect
if ldd ./osea-translate | grep 'not found'; then
    sudo apt-get update -qq
    gdal=$(apt-cache depends libgdal-dev | awk '/Depends: libgdal[0-9]/ {print $2}')
    sudo apt-get install -y --no-install-recommends "${gdal:?missing GDAL runtime package}" libcairo2 libxml2
fi
./osea-translate classify </dev/null
echo "OSEA_TRANSLATE=$PWD/osea-translate" >> "$GITHUB_ENV"
