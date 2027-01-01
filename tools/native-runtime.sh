#!/bin/bash
# Copyright (c) 2026 Mikhail Grushinskiy
# Read-only workers receive the translator built by their plan job.
set -euo pipefail
source tools/ubuntu.sh
chmod +x osea-translate osea-inspect
bash tools/check-native.sh ./osea-translate ./osea-inspect
# The translator looks for its libraries here before it asks the system.
if [[ -s runtime.tar.zst && ! -s runtime/packages ]]; then
    mkdir -p runtime
    zstd -dcq runtime.tar.zst | tar -C runtime --no-same-owner -x || rm -r runtime
fi
if ldd ./osea-translate | grep 'not found'; then
    ubuntu_apt update -qq
    install_runtime runtime-debs
fi
if [[ ${1:-} == bands ]]; then exit 0; fi
if [[ ${1:-} != tools ]]; then
jq -e --slurpfile controls config/europe.json \
    --arg translation "$(sha256sum config/translation.json | cut -d' ' -f1)" \
    --arg bindings "$(sha256sum config/bindings.json | cut -d' ' -f1)" '
    .translationSha256 == $translation and .bindingIndex == $bindings and
    .roadMetres == $controls[0].roadMetres and .shoreMetres == $controls[0].shoreMetres
' plan.json >/dev/null
fi
./osea-translate classify </dev/null
echo "OSEA_TRANSLATE=$PWD/osea-translate" >> "$GITHUB_ENV"
