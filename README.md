# osm-chart-tiles

European community nautical vectors with a standalone C++20 reader. Each `.osea` tile carries its own shoreline, land and unknown-depth water, plus queryable OSM features and relationships.

**Evaluation data only. Unsafe for navigation.** This is a custom, S-101-modelled format. Coverage is partial, model bindings are provisional, and the data have no hydrographic authority. The signed final 2.1.0 Feature Catalogue still needs independent verification.

[Regional prerelease](https://github.com/bareboat-necessities/osm-chart-tiles/releases/tag/tiles-europe-v1) · [Stable catalog](https://github.com/bareboat-necessities/osm-chart-tiles/releases/download/tiles-europe-v1/catalog.json) · [Format](docs/format.md) · [Mapping and policies](docs/model.md) · [Validation and limitations](docs/validation.md)

## What is available

[The v1 plan](config/europe-v1.json) defines ten geographic windows. Helsinki, Stockholm, IJmuiden, Warnemünde, Malchow, Mirow, Venice, Monaco, Bergen and the Norwegian Sea exercise the initial pipeline. There are twelve disjoint quarter-degree cells. The basemap covers each built cell. Nautical source coverage is limited to the sampled windows and complete crossing objects. Outside the samples, absence of nautical features conveys no information. See the preservation report for incomplete relations.

The project is independent of any chartplotter. It uses the OpenCPN OSMSHP 2024.4 shapefiles. The Full level supplies the resolved shoreline for context filtering. OSM water relations including the Venetian Lagoon supply traceable corrections. No external basemap is required at runtime.

## Build the reader

On Debian Trixie with CMake, libzstd, nlohmann JSON and OpenSSL Crypto installed:

```sh
sudo apt-get install build-essential cmake pkg-config libssl-dev libzstd-dev nlohmann-json3-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
cmake --build build -j4
cmake --install build --prefix "$HOME/.local"
```

In a consumer use `find_package(osea 1 CONFIG REQUIRED)` and `target_link_libraries(client PRIVATE osea::osea)`. The [example CLI](examples/inspect.cpp) and [consumer build](tests/consumer/CMakeLists.txt) use the public interface. GIS, SQLite, Python, Vulkan and renderers are absent from the runtime dependency graph.

```cpp
#include <osea/reader.hpp>
#include <iostream>
int main() {
    auto catalog = osea::Catalog::open("out-release/catalog.json");
    osea::Query query;
    query.bounds = {24.956, 60.140, 25.013, 60.165};
    query.scale = 25000;
    for (const auto& tile : catalog.query(query.bounds)) {
        osea::read(tile, query, [](osea::Feature&& f) {
            if (f.ownsSymbol) std::cout << f.id << " " << f.type << '\n';
        });
    }
}
```

Catalog queries include display reach by default. Draw all applicable fragments, fill polygons without strokes and stroke only `realEdges`. Place a component assembly's label once at its owner. Set scale to zero to inspect hidden features. Query by logical ID across tiles to resolve fragments. Information records are embedded under `osea:information`. Use a separate read call per worker. A stop token interrupts between frames, decoder iterations and rows. Verify each downloaded tile with `osea::verify` before caching it. Partial reads check only decoded frames.

## Download and inspect

Use Python 3.12 on Linux for the data tools. The commands below use a virtual environment. On Debian install python3-venv, curl and fonts-dejavu-core first. Building from source distributions may require libgdal-dev.

```sh
python3 -m venv .venv
. .venv/bin/activate
python -m pip install -r requirements.txt
python tools/distribution.py out-release
build/osea-inspect out-release/catalog.json --verify
build/osea-inspect out-release/catalog.json --bounds 4.485 52.447 4.564 52.482 --scale 25000 --dump
python tools/audit.py out-release
python tools/preview.py build/osea-inspect out-release/catalog.json out-preview.png
```

For a smaller install, run `python tools/distribution.py out-release --packs-only`. The C++ reader only needs the catalog and the pack files. The full installation includes the inputs and evidence needed by the audit and replay tools.

The downloader verifies complete bounded packs and their tiles before switching the local manifest. It tries the previous catalog on failure. The evaluation package also contains replay snapshots, a PNG comparison, measurements and a preservation report. The catalog lists their exact names. No HTTP range behavior is assumed.

### Extract individual .osea files

The inspection tool can copy the original tiles to a new directory. It checks each slice against its catalog digest and verifies all five surface levels. The bounds select complete tiles, including those with display reach into the requested area. Scale and section options filter query results without changing the saved tile.

```sh
build/osea-inspect out-release/catalog.json --bounds 12.33 45.42 12.35 45.44 --extract out-venice
build/osea-inspect out-venice/122500000_452500000.osea --features-only --id r2289364/Bridge --dump
build/osea-inspect out-venice/122500000_452500000.osea --surfaces-only --level 4
```

Keep the catalog for attribution and region-specific source records. Level 0 selects Crude and level 4 selects Full.

## Tests and generation

```sh
cmake -S . -B build -DBUILD_TESTING=ON -DPython3_EXECUTABLE="$(command -v python)"
cmake --build build -j4
ctest --test-dir build --output-on-failure
python tools/sources.py cache --bathymetry
mkdir -p out
python tools/snapshot.py freeze cache out
python tools/generate.py cache out --bathymetry
python tools/distribution.py out-release --from-dir out
python tools/audit.py out-release
python tools/measure.py out out-release
```

For a single region add `venice` after `cache` in acquisition and after `out` in generation. Add `--regions venice` to assembly. Use new output directories per build. Five global shapefile archives and optional ETOPO need several GiB of scratch space. Source manifests separate basemap and OSM dates. A refresh replaces mutable API inputs. Offline generation uses a frozen lock and refuses differing hashes. The PBF and XML paths share typed revision resolution in temporary SQLite. Snapshot preparation extracts relation members from larger city PBFs and archives only the relevant subsets. Reference inputs cannot introduce unrelated businesses, streets or buildings as independent features.

To replay the release after acquiring the pinned basemap and optional ETOPO, run `python tools/snapshot.py restore out-release cache`, then generate directly from the restored lock. Keep the fixed source inputs accessible on the first restore. Avoid refreshing between restore and generation. Use a new directory for output.

## Publishing

The [European workflow](.github/workflows/europe.yml) runs from `main` on the **third day of every month at 04:17 UTC**. It refreshes the configured OSM windows, including the live origins of pinned comparison samples and the latest Monaco PBF. It keeps the shared basemap and bathymetry versions fixed. Pass `--refresh` to `tools/sources.py` for the same inputs locally. Without it, the supplied historical comparisons remain available. Release snapshots make the selected data replayable.

Pull requests test the reader, policies and publication behavior on amd64 and arm64. Manual runs can build one region for inspection. Only complete runs on `main` with the scheduled event or explicit publish input, and explicit promotions to `release/tiles-europe-v1`, may publish. Failed jobs can be rerun with successful region artifacts retained for five days.

Every run rebuilds all selected regions so neighboring features, visibility and shoreline corrections are reconsidered. The [publisher](tools/publish.py) compares tile identities and digests, coverage, policy versions and chart metadata with the last verified catalog. If the chart is unchanged it performs **zero release uploads**. A different Git commit, download timestamp, source packaging or benchmark timing alone cannot trigger a release. The run still has its own measurements in the workflow artifacts.

When the chart changes, unchanged tiles retain their pack and offset. The coordinator packages only new or changed tiles, checks the resulting catalog in Python and C++, then uploads only missing content hashes, including changed evidence and source snapshots. Removed tiles disappear from the active index. Reused packs may include [unreferenced ranges](docs/format.md). Use the current reader to open these catalogs.

The coordinator checks the retained and proposed asset count, verifies immutable uploads, preserves a working previous catalog and replaces the stable entry last. Replacement can leave a short gap. The next run can repair a missing stable entry without republishing data. Keep the previous local generation until verification succeeds. The job summary lists the reused tiles and actual release uploads.

See [source credits and limitations](docs/model.md) before redistributing data. The code is MIT licensed. The database and the preview have separate attribution requirements.
