#!/bin/bash
# Ubuntu 24.04 Actions runners. Compile once and share within this run.
set -euo pipefail
source tools/ubuntu.sh
ubuntu_apt update -qq
ubuntu_apt install -y --no-install-recommends libssl-dev nlohmann-json3-dev libzstd-dev \
    libosmium2-dev libprotozero-dev libgeos-dev libgdal-dev libsqlite3-dev libexpat1-dev zlib1g-dev \
    libcairo2-dev libxml2-dev osmium-tool jq fonts-dejavu-core
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DOSEA_GENERATOR=ON
cmake --build build --parallel 3
install -m 755 build/generator/osea-translate .
install -m 755 build/osea-source-inspect ./osea-inspect
bash tools/check-native.sh ./osea-translate ./osea-inspect
echo "OSEA_TRANSLATE=$PWD/osea-translate" >> "$GITHUB_ENV"
