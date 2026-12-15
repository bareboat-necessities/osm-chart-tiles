# osm-chart-tiles

European community nautical vectors with a standalone C++20 reader. Each `.osea` tile carries its own shoreline, land and unknown-depth water, plus queryable OSM features and relationships.

**Evaluation data only. Unsafe for navigation.** This is a custom, S-101-modelled format. Coverage is partial, model bindings are provisional, and the data have no hydrographic authority. The signed final 2.1.0 Feature Catalogue still needs independent verification.

[European prerelease](https://github.com/bareboat-necessities/osm-chart-tiles/releases/tag/tiles-europe-v1) · [Stable catalog](https://github.com/bareboat-necessities/osm-chart-tiles/releases/download/tiles-europe-v1/catalog.json) · [Format](docs/format.md) · [Mapping and policies](docs/model.md) · [Validation and limitations](docs/validation.md)

## What is available

The [stable catalog](https://github.com/bareboat-necessities/osm-chart-tiles/releases/download/tiles-europe-v1/catalog.json) lists actual published coverage. The original prerelease covers only twelve tiles in ten [validation windows](config/europe-v1.json). The [coastal workflow](.github/workflows/coast.yml) publishes verified regions throughout each build. A failed or pending region keeps its previously published tiles. On the first build, cells without a verified version remain unavailable.

The [coastal plan](config/coast-v1.json) selects quarter-degree cells from the Full shoreline near marine water. It includes the Atlantic islands, the Arctic, the North and Baltic seas, the Mediterranean and the Black Sea. The [inland plan](config/inland-v1.json) adds 3,913 non-overlapping cells, including Lake Ladoga, the Neva, the Narva, Lake Onega, and river and lake corridors across Europe to the Urals. The combined target is 10,478 cells from 133 extracts plus the offshore Norwegian Sea control. The eastern envelope approximates the Ural divide. This is a selection of major waterways, with gaps on some tributaries and small lakes. The available Geofabrik polygons limit nautical coverage, especially across international and offshore boundaries. A tile includes its whole surface. No claim of exhaustive OSM coverage follows from its presence.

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

The translator and reader run as C++20 executables. Python 3.12 is used for source acquisition, geographic planning, independent checks, previews and release coordination. The commands below use a virtual environment. On Debian install python3-venv, curl and fonts-dejavu-core first. Building from source distributions may require libgdal-dev.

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

For a smaller install, run `python tools/distribution.py out-release --packs-only`. The C++ reader only needs the catalog and the pack files. The full installation includes the published evidence. The coastal generation records the hashes of regional inputs without redistributing entire upstream extracts.

The downloader verifies complete bounded packs and their tiles before switching the local manifest. It tries the previous catalog on failure. The evaluation packages include a PNG comparison and preservation report. The small validation builds also include their replay snapshots and measurements. The catalog lists their exact names. No HTTP range behavior is assumed.

### Extract individual .osea files

The inspection tool can copy the original tiles to a new directory. It checks each slice against its catalog digest and verifies all five surface levels. The bounds select complete tiles, including those with display reach into the requested area. Scale and section options filter query results without changing the saved tile.

```sh
build/osea-inspect out-release/catalog.json --bounds 12.33 45.42 12.35 45.44 --extract out-venice
build/osea-inspect out-venice/122500000_452500000.osea --features-only --id r2289364/Bridge --dump
build/osea-inspect out-venice/122500000_452500000.osea --surfaces-only --level 4
```

Keep the catalog for attribution and region-specific source records. Level 0 selects Crude and level 4 selects Full.

## Tests and small validation builds

```sh
sudo apt-get install libosmium2-dev libprotozero-dev libgeos-dev libgdal-dev libexpat1-dev zlib1g-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DOSEA_GENERATOR=ON -DBUILD_TESTING=ON -DPython3_EXECUTABLE="$(command -v python)"
cmake --build build -j4
export OSEA_TRANSLATE="$PWD/build/generator/osea-translate"
ctest --test-dir build --output-on-failure
python tools/sources.py cache --bathymetry
mkdir -p out
python tools/snapshot.py freeze cache out
"$OSEA_TRANSLATE" windows cache out --bathymetry
python tools/distribution.py out-release --from-dir out
python tools/audit.py out-release
python tools/measure.py out out-release
```

For a single region add `venice` after `cache` in acquisition and after `out` in generation. Add `--regions venice` to assembly. Use new output directories per build. Five global shapefile archives and optional ETOPO need several GiB of scratch space. Source manifests separate basemap and OSM dates. A refresh replaces mutable API inputs. Offline generation uses a frozen lock and refuses differing hashes. The C++ translator reads XML and PBF with libosmium and keeps a sparse location index. Coastal workers use a sorted, memory-mapped revision journal to suppress obsolete copies. Snapshot preparation extracts relation members from larger city PBFs and archives only the relevant subsets. Reference inputs cannot introduce unrelated businesses, streets or buildings as independent features.

To replay a validation-window release after acquiring the pinned basemap and optional ETOPO, run `python tools/snapshot.py restore out-release cache`, then generate directly from the restored lock. Keep the fixed source inputs accessible on the first restore. Avoid refreshing between restore and generation. Use a new directory for output.

## Automatic coastal generation

[Coastal Europe](.github/workflows/coast.yml) runs on **the third day of each month at 04:17 UTC** and on changes to the geographic policy on main. A manual run with an extract ID such as `malta` builds only a pilot and cannot publish. Leave the ID empty for Europe. Manual publication also requires the publish switch on main. The [ten-window workflow](.github/workflows/europe.yml) is manual and cannot update the release.

1. Select shoreline cells using the pinned OpenCPN Full data. A 32-pixel-per-degree Low mask flood-filled from the configured seas suppresses inland lakes, allowing one cell of tolerance for the coarser geometry. The [versioned grid](config/coast-grid-v1.json) pins the intersection with the Geofabrik extract boundaries. Each run freezes the Geofabrik split from two UTC dates earlier, allowing time for regional files to be published. All regional replication timestamps must agree. It checks that all original control windows remain accounted for.
2. Process up to fourteen [regional PBFs](https://download.geofabrik.de/) in parallel. Each worker resolves member ways before routing complete objects into 0.06° padded windows. Separate runners retry failed downloads twice. The inventory records URLs, PBF replication times, SHA-256 hashes and source-level geometry rejections. Incomplete relations are excluded and reported. The workflow does not splice a broken polygon together from partial extracts.
3. The [release coordinator](.github/workflows/rolling.yml) checks for new artifacts every 20 to 45 seconds between publication batches. It dispatches [read-only workers](.github/workflows/regional.yml) as soon as all inputs for a region are present. The current plan has 518 regions of at most 72 cells, plus the offshore control. The coordinator can dispatch up to 32 regions at a time in batches, each with three C++ worker threads. Actual concurrency depends on available Actions runners. Select the newest revision for each typed OSM identity. A sorted version index in each extract artifact suppresses obsolete copies even if a newer version moved outside the overlapping cell or lost its nautical tags. Each job verifies its cells through the C++ reader and checks all five surface levels. Shared edges are compared across jobs before publication. The validation windows are also used as preview cameras.
4. The coordinator checks the frozen plan, source revisions, tile ownership, preservation counts, pack contents and the five surface levels. It compares shared boundaries with the live catalog. If a boundary changes, neighboring replacements can be published together. Other ready regions proceed. The stable catalog shows usable coverage after each batch. The final batch includes the European preview.

The coordinator has exclusive access to the release. The Actions run logs show dispatched worker links and tile counts. A failed generation leaves every successful update live. Worker artifacts and per-cell evidence are retained for seven days. To resume after correcting a failure, rerun failed input jobs if needed, then dispatch **Publish ready coastal regions** on main with the original **Coastal Europe** run ID. The coordinator checks the producing workflow and pinned plan, skips committed regions for that plan and retries missing work. A change to the coordinator workflow on main also attaches to an active automatic generation. An attached coordinator can recover failed downloads on up to six runners using the same dated source URLs. It verifies the recovery artifact digests before combining inputs. A PR or pilot cannot publish.

To run the same small pilot locally, install the reader and generation dependencies above and use a clean directory for each stage.

```sh
mkdir -p out-coast
python tools/coast_plan.py cache out-coast/plan.json --pilot malta
curl -fL "$(python -c 'import json; print(json.load(open("out-coast/plan.json"))["sources"]["malta"])')" -o out-coast/malta.osm.pbf
"$OSEA_TRANSLATE" route out-coast/plan.json malta out-coast/malta.osm.pbf out-coast/routed
"$OSEA_TRANSLATE" build out-coast/plan.json 0 cache out-coast/routed out-coast/cells 3
python tools/coast_assemble.py out-coast/plan.json out-coast/cells out-coast/product
build/osea-inspect out-coast/product/catalog.json --verify
```

To revise geographic coverage, install `scipy==1.17.0` and run `python tools/coast_plan.py cache out-coast/plan.json --write-grid config/coast-grid-v1.json`. Review changes to the input URLs and grid spans before committing. Each span stores the latitude row, first longitude column and exclusive last column in quarter degrees. The source index hash is independent of the monthly OSM revisions.

Rebuild the inland selection separately with `python tools/coast_plan.py cache config/inland-grid-v1.json --inland`. The two pinned [Natural Earth](https://www.naturalearthdata.com/) public domain 1:10m layers select cells only. Their lines and polygons never enter the chart. The [additional grid](config/inland-grid-v1.json) excludes every cell already in the coastal plan. The existing source ordinals are kept and the new sources appended.

For a repeat build, save the plan and each original PBF. Pass each saved PBF to `osea-translate route PLAN SOURCE PBF OUTPUT` and compare its hash to the published source inventory. Dated upstream URLs can expire.

## Publishing

Every run rebuilds all selected regions so neighboring features, visibility and shoreline corrections are reconsidered. The [publisher](tools/publish.py) compares tile identities and digests, coverage, policy versions and chart metadata with the last verified catalog. If the chart is unchanged it performs **zero release uploads**. A different Git commit, download timestamp, source packaging or benchmark timing alone cannot trigger a release. Worker timings remain in Actions logs.

When the chart changes, unchanged tiles retain their pack and offset. The coordinator packs only new or changed tiles within each region. It verifies the new bytes and the combined index with Python and C++ and uploads missing content hashes with up to three concurrent immutable uploads. The retained slices must match the verified release inventory. The reader option `--catalog-only` checks the index without opening packs. Reused packs may include [unreferenced ranges](docs/format.md). Use the current reader to open these catalogs.

At 850 staged and existing assets, the coordinator retires older manifests while protecting both live generations, their dependencies and the candidate. The coordinator checks the retained and proposed asset count, verifies immutable uploads, preserves a working previous catalog and replaces the stable entry last. Replacement can leave a short gap. The next run can repair a missing stable entry without republishing data. Keep the previous local generation until verification succeeds. The job summary lists the reused tiles and actual release uploads.

See [source credits and limitations](docs/model.md) before redistributing data. The code is MIT licensed. The database and the preview have separate attribution requirements.
