#!/usr/bin/env bash
# Copyright (c) 2026 Mikhail Grushinskiy
# Digest of the generator code that shapes European tiles. The European plan
# records it, so a code change rebuilds every region. The paths follow the
# push filter of Coastal Europe. Keep the two lists in step.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
git ls-files -s -- generator include/osea/reader.hpp src/frames.hpp \
    ':!generator/packs.cpp' ':!generator/bands.cpp' \
    ':!generator/frame.cpp' ':!generator/frame.hpp' ':!generator/index.cpp' ':!generator/index.hpp' ':!generator/seal.cpp' \
    ':!generator/bathymetry.cpp' ':!generator/hydro_attach.hpp' ':!generator/hydro_raster.hpp' ':!generator/hydro_topology.hpp' \
    ':!generator/helgoland.cpp' ':!generator/hydro.cpp' ':!generator/hydro_tiles.cpp' ':!generator/sylt.cpp' ':!generator/bsh_benchmark.cpp' | sha256sum | cut -d' ' -f1
