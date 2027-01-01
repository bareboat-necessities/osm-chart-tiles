#!/bin/bash
# Copyright (c) 2026 Mikhail Grushinskiy
# Ubuntu 24.04 Actions runners. Compile once and share within this run.
set -euo pipefail
source tools/ubuntu.sh
if [[ -n ${OSEA_PACKAGE_MANIFEST:-} ]]; then
    cache=$RUNNER_TEMP/osea-debs
    archives=$(mktemp -d)
    chmod 755 "$archives"
    seed_archives "$OSEA_PACKAGE_MANIFEST" "$cache" "$archives"
    ubuntu_build_packages -o Dir::Cache::archives="$archives" -o APT::Keep-Downloaded-Packages=true
    # Save only this resolution, excluding APT's lock and partial downloads.
    if [[ -d $cache ]]; then mv "$cache" "$RUNNER_TEMP/osea-prior-debs"; fi
    mkdir "$cache"
    find "$archives" -maxdepth 1 -type f -name '*.deb' -exec cp -t "$cache" {} +
else
    ubuntu_apt update -qq
    ubuntu_build_packages
fi
# "tools" compiles only what the chart jobs run.
testing=ON targets=()
if [[ ${1:-} == tools ]]; then
    testing=OFF targets=(--target osea-translate osea-source-inspect osea-inspect osea-bathymetry osea-helgoland)
fi
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DOSEA_GENERATOR=ON -DBUILD_TESTING=$testing -DOSEA_DEPTH_TEST_PYTHON=/usr/bin/python3
# nproc alone reports one core, because the jobs set OMP_NUM_THREADS.
cmake --build build --parallel "$(nproc --all)" "${targets[@]}"
install -m 755 build/generator/{osea-translate,osea-bathymetry,osea-helgoland} .
install -m 755 build/osea-source-inspect ./osea-inspect
install -m 755 build/osea-inspect ./public-inspect
bundle_runtime ./osea-translate runtime.tar.zst /usr/share/proj/proj.db
bash tools/check-native.sh ./osea-translate ./osea-inspect
echo "OSEA_TRANSLATE=$PWD/osea-translate" >> "$GITHUB_ENV"
