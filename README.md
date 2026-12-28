# osm-chart-tiles

[Hydrographic import and candidate measurements](docs/hydro.md) · [Source licences and restrictions](docs/hydro-rights.md)

Community nautical vectors with standalone readers in C++20 and [TypeScript](typescript/src/osea.ts). Each `.osea` tile carries its own shoreline, land and unknown-depth water, plus queryable OSM features and relationships.

**Evaluation data only. Unsafe for navigation.** This is a custom, S-101-modelled format. Coverage is partial, model bindings are provisional, and the data have no hydrographic authority. The signed final 2.1.0 Feature Catalogue still needs independent verification.

[European catalog release](https://github.com/bareboat-necessities/osm-chart-tiles/releases/tag/tiles-europe-catalog-v7) · [Stable catalog](https://github.com/bareboat-necessities/osm-chart-tiles/releases/download/tiles-europe-catalog-v7/charts.json.zst) · [Format](docs/format.md) · [Mapping and policies](docs/model.md) · [Validation and limitations](docs/validation.md)

## What is available

The [stable catalog](https://github.com/bareboat-necessities/osm-chart-tiles/releases/download/tiles-europe-catalog-v7/charts.json.zst) lists actual published coverage. Bands 4 and 5 share a single physical chart for each quarter-degree cell. The reader selects its logical view and skips unrelated compressed blocks. The S-101-style scale minimum still governs visibility within the band. Only request the band for the current display denominator. Use the five-band reader with a fresh catalog and matching packs. Readers built for a different band table reject this catalog.

| Band | Display denominator | Grid | Surface | Detail |
| --- | ---: | ---: | --- | --- |
| 1 Overview | > 2,000,000 | 15° | Low | Major lights, shipping lanes, principal fairways and waterway axes, countries, borders, territorial seas, capitals, water bodies, islands and high summits |
| 2 General | > 700,000 to 2,000,000 | 5° | Medium | Navigation lines, local fairways, additional river and canal axes, and regional names alongside Overview features |
| 3 Coastal | > 200,000 to 700,000 | 1.25° | High | Named bays and channels, fairways, routes, waterways and major aids |
| 4 Approach | > 65,000 to 200,000 | 0.25° | Generalized where valid | Harbor entrances and waterways |
| 5 Harbor | ≤ 65,000 | 0.25° | Full | Port facilities, marks, piers, slips and all retained detail |

Bands 1–3 use OpenCPN OSMSHP Low, Medium and High respectively. They simplify complete records before clipping at tile edges. They restore mapped water areas using the verified regional water mask. All five bands keep the Partially Unsurveyed pattern enabled on unknown-depth water. The release catalog records the per-band tolerances in `broadSurface`. The [reference sources](config/geography.json) provide geographic names, peaks and international land boundaries for Overview and General. [Territorial seas and other limits at sea](docs/model.md#maritime-limits) come from OSM and have no legal authority. River axes and nautical features come from the regional OSM data. [Selection details](docs/model.md#public-band-selection)

The public grid spans 45°W to 75°E and 15°N to 75°N across all five bands. Overview and General retain their original 18 geographic regions, plus additional 15° regions containing verified working cells. Coastal covers the parents of published detail cells inside this rectangle. Every detail cell provides Approach and Harbor. Harbor stays active through the closest zoom. The Canaries and western Azores are included. The public grid excludes all cells north of 75°N. Background shoreline coverage does not imply complete thematic coverage.

The [public footprint](config/detail-exclusions.json) prioritizes sea approaches. Bands 4 and 5 cover the coast and selected lower rivers, including the Thames, Rhine delta, Neva and lower Danube. Deep inland stretches generally stop at General. Coastal remains wherever a 1.25° parent contains a retained quarter-degree cell. Overview and General still use all working cells. This selection describes geographic coverage only and does not establish navigability. The catalog and all unique packs must fit in 1 GB (1,000,000,000 bytes).

The mask lists southwest corners in quarter degrees, longitude first. The [selection tool](tools/sea-approaches.cpp) uses the frozen grid after the DEU, RUS and inland exclusions. It flood-fills eight-connected water from the configured sea seeds on the High and Full OSMSHP grids (128 and 256 pixels per degree), keeps cells reached by either, caps the Dnipro above its estuary, then restores selected river, port and offshore cells and fills enclosed gaps up to four cells. Finally it keeps the 331 cells in the [destination inventory](config/inland-destinations.json). These include Manchester and Dublin, Hamburg and Bremen, Lübeck, Berlin, Duisburg, Brussels, Ghent and Bruges, Seville, Rome, Belgrade, Tampere, selected Polish Baltic approaches, the Vistula from Warsaw to its delta, the Elbląg Canal area, the Great Masurian Lakes, Szczecin, Ladoga, Onega, Peipus and Pskov, the Svir, Narva and Neva, selected French and British canal reaches and city waterfronts including Paris, Prague, Geneva and Zurich. A lock or narrow channel can interrupt raster connectivity. Check the named approach windows before changing the mask.

To reproduce the `interior` exclusions after acquiring the pinned shapes, run

```sh
c++ -std=c++20 -O2 tools/sea-approaches.cpp $(gdal-config --cflags) $(gdal-config --libs) -o /tmp/sea-approaches
/tmp/sea-approaches cache > /tmp/interior.json
jq -e --slurpfile cells /tmp/interior.json '.interior == $cells[0]' config/detail-exclusions.json
```

[Waterfront buildings](docs/model.md#dense-waterfronts) appear in detail bands only when isolated by more than 100 m or identified as landmarks, public facilities or transport sites. Marine features keep their own chart rules. The publisher also filters tiny ordinary outbuildings and unnamed minor roads. [Inland water and road selection](docs/model.md#inland-lakes-and-roads) limits isolated ponds and minor road detail. OSEA 7 requires fresh downloads and a version 7 reader.

The pinned source inventory includes historical Arctic cells, but the producer excludes all cells above 75°N before routing. The [coastal plan](config/coast.json) selects quarter-degree cells from the Full shoreline near marine water. It includes the Atlantic islands, the Arctic, the North and Baltic seas, the Mediterranean and the Black Sea. The [inland plan](config/inland.json) adds 3,913 non-overlapping cells, including Lake Ladoga, the Neva, the Narva, Lake Onega, and river and lake corridors across Europe to the Urals. A separate [destination inventory](config/inland-destinations.json) adds 56 quarter-degree cells without renumbering baseline jobs. The 9,503 regional cells use the same 133 extracts. The independent maritime supplement and the Norwegian Sea control complete the working inventory. The eastern envelope approximates the Ural divide. This is a selection of major waterways, with gaps on some tributaries and small lakes. The available Geofabrik polygons limit nautical coverage, especially across international and offshore boundaries. A tile includes its whole surface. No claim of exhaustive OSM coverage follows from its presence.

The project is independent of any chartplotter. It uses the OpenCPN OSMSHP 2024.4 shapefiles. The Full level supplies the resolved shoreline for context filtering. OSM water relations including the Venetian Lagoon supply traceable corrections. No external basemap is required at runtime.

## Build the reader

On Debian Trixie with CMake, libzstd, nlohmann JSON and OpenSSL Crypto installed:

```sh
sudo apt-get install build-essential cmake pkg-config libssl-dev libzstd-dev nlohmann-json3-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
cmake --build build -j4
cmake --install build --prefix "$HOME/.local"
```

In a consumer use `find_package(osea 7 CONFIG REQUIRED)` and `target_link_libraries(client PRIVATE osea::osea)`. The [example CLI](examples/inspect.cpp) and [consumer build](tests/consumer/CMakeLists.txt) use the public interface. GIS, SQLite, Vulkan and renderers are absent from the runtime dependency graph.

```cpp
#include <osea/reader.hpp>
#include <iostream>
int main() {
    auto catalog = osea::Catalog::open("out-release/catalog.json");
    osea::Query query;
    query.bounds = {24.956, 60.140, 25.013, 60.165};
    query.scale = 25000;
    for (const auto& tile : catalog.query(query.bounds, query.scale)) {
        osea::read(tile, query, [](osea::Feature&& f) {
            if (f.ownsSymbol) std::cout << f.id << " " << f.type << '\n';
        });
    }
}
```

Catalog queries include display reach by default. The reader builds a per-band spatial index when opening a catalog. Call `rebuildIndex()` after editing the public tile list. Draw all applicable fragments, fill polygons without strokes and stroke only `realEdges`. Place a component assembly's label once at its owner. Set scale to zero to inspect hidden features. Query by logical ID across tiles to resolve fragments. Information records are embedded under `osea:information`. Use a separate read call per worker. A stop token interrupts between frames, decoder iterations and rows. Verify each downloaded tile with `osea::verify` before caching it. Partial reads check only decoded frames.

Set `query.layers` to skip whole blocks of other layers, such as shore services. `Stats::unknown` counts names that a newer producer added. An object of a newer class arrives as `osea:Unknown-<number>` and can be a hazard, so show it.

`osea::NameIndex` searches places and `osea::WaterwayGraph` finds a way along rivers and canals. Each 15° square has one [index file](docs/format.md#indexes) of both kinds.

```sh
build/osea-inspect out-release/catalog.json --find "maeslant"
build/osea-inspect out-release/catalog.json --route 4.12 51.98 4.48 51.90 --vessel 2.1 4.5 12 15
```

A route is a planning aid only. It knows the limits in OpenStreetMap and nothing about depth, traffic or closures.

## TypeScript

The [TypeScript reader](typescript/src/osea.ts) runs in browsers, workers and Node without dependencies. Pass it a Zstandard decoder that accepts a dictionary. Node 22.19 and 24.6 have one built in.

```ts
import { readSlice } from './typescript/src/osea.ts';
import { inflate } from './typescript/src/node.ts';

for (const f of readSlice(slice, { band: 5, scale: 10000, layers: ['aids', 'hazards'] }, inflate))
  if (f.ownsSymbol) console.log(f.id, f.type, f.anchor);
```

## Geographic releases

Start with [charts.json.zst](https://github.com/bareboat-necessities/osm-chart-tiles/releases/download/tiles-europe-catalog-v7/charts.json.zst). It indexes all published areas. A viewer only needs this catalog and the packs for its viewport. Its [release addresses](docs/format.md#catalog) locate every file.

| Release tag | Contents |
| --- | --- |
| `tiles-europe-catalog-v7` | Stable catalog and immutable catalog snapshots |
| `tiles-europe-v7-n45-e0` | Example area covering 45°N to 60°N and 0° to 15°E, including Amsterdam |
| `tiles-europe-v7-n45-w15` | Adjacent area covering 45°N to 60°N and 15°W to 0°, including Dublin |

Each geographic release covers a [15° square](docs/format.md#geographic-releases). The [scale publisher](.github/workflows/bands.yml) freezes the latest verified regional working set after coastal production and manual resumes. If production starts with holes in previously published coverage, the coordinator requests an early release as soon as the last missing public cell returns. The publisher checks that every previously published source cell is present, then builds and verifies all bands before changing the public catalog. If a run fails, the previous public snapshot remains usable. The public reader accepts only OSEA 7. Use fresh downloads.

## Download and inspect

Build the generator as described below, then run these commands.

```sh
export OSEA_TRANSLATE="$PWD/build/generator/osea-translate"
export OSEA_INSPECT="$PWD/build/osea-inspect"
bash tools/release.sh install out-release
build/osea-inspect out-release/catalog.json --scale 25000 --bounds 4.485 52.447 4.564 52.482 --dump
build/osea-inspect out-release/catalog.json --scale 5000 --bounds 12.33 45.42 12.35 45.44 --extract out-venice
```

Use `--verify` without a scale to verify all five bands. A scale of zero selects the finest local view and bypasses SCAMIN. Use `--render-only` or `query.inspection = false` to skip supplementary tags and the UTC timestamp. Keep the catalog for attribution and source dates.

## Tests and small validation builds

```sh
# GEOS 3.12 or newer is required by the generator.
sudo apt-get install libosmium2-dev libprotozero-dev libgeos-dev libgdal-dev libsqlite3-dev libexpat1-dev zlib1g-dev libcairo2-dev libxml2-dev curl jq osmium-tool fonts-dejavu-core unzip xz-utils
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DOSEA_GENERATOR=ON -DBUILD_TESTING=ON
cmake --build build -j4
export OSEA_TRANSLATE="$PWD/build/generator/osea-translate"
ctest --test-dir build --output-on-failure
export OSEA_INSPECT="$PWD/build/osea-source-inspect"
bash tools/sources.sh freeze cache out --bathymetry
"$OSEA_TRANSLATE" windows cache out --bathymetry
"$OSEA_TRANSLATE" pack out out-release
"$OSEA_TRANSLATE" audit out-release
bash tools/measure.sh out out-release
bash tools/sources.sh geography cache
"$OSEA_TRANSLATE" bands out-release cache out-charts
build/osea-inspect out-charts/catalog.json --verify
```

To measure full and partial reads on Linux with glibc, build the [reader benchmark](tools/reader-bench.cpp) with `c++ -std=c++20 -O3 -Iinclude tools/reader-bench.cpp build/libosea.a -lzstd -lcrypto -o build/reader-bench`. Run `build/reader-bench out-charts/catalog.json` against the local packs.

The optional final worker count for `bands` ranges from 1 to 8 and defaults to 4. The generator uses an in-memory SQLite R-tree over groups of nearby shoreline records. It checks the original double-precision bounds and restores the original clipping order before reading geometry. SQLite is a generator dependency only.

The European publisher freezes the working catalog once. Four native runners divide the geographic regions by compressed input size and download the packs their regions need. Workers encode tiles concurrently, then one writer per runner packs the results in fixed order. Each runner verifies its local output, including packs that already exist in the release. The final job checks the exact cell set, joins the catalogs in geographic order and verifies release assets before moving the public pointer.

An automatic follow-up checks for a successful publication of the same commit before installing build dependencies. It skips compilation and generation only when both catalog hashes, the independent coverage checks and the live pack inventory agree. A manual run always rebuilds. Native CI builds refresh the Ubuntu package indexes and reuse downloaded packages only when their SHA-256 hashes match the current APT plan for that architecture.

The first job of a workflow compiles the chart tools and packs the libraries they need into `runtime.tar.zst`. Later jobs unpack that file beside the tools, so they install no packages. GitHub caches the tools with their libraries under a hash of the source, and a run without code changes compiles nothing. If a library is missing, the job installs the Ubuntu packages instead. These files stay out of the chart releases.

For a single region add `venice` after `out` in acquisition and generation. Append `venice` to the pack command. Use new output directories per build. Five global shapefile archives and optional ETOPO need several GiB of scratch space. Source manifests separate basemap and OSM dates. A refresh replaces mutable API inputs. Offline generation uses a frozen lock and refuses differing hashes. The C++ translator reads XML and PBF with libosmium and keeps a sparse location index. Coastal workers use a sorted, memory-mapped revision journal to suppress obsolete copies. Snapshot preparation extracts relation members from larger city PBFs and archives only the relevant subsets. Reference inputs cannot introduce unrelated businesses, streets or buildings as independent features.

To replay a validation-window release after acquiring the pinned basemap and optional ETOPO, run `bash tools/sources.sh restore out-release cache`, then generate directly from the restored lock. Keep the fixed source inputs accessible on the first restore. Avoid refreshing between restore and generation. Use a new directory for output.

## Automatic coastal generation

[Coastal Europe](.github/workflows/coast.yml) runs on **Wednesdays at 04:17 UTC** and on changes to the geographic policy, generator or shared frame reader on main. Reader changes retry missing cells before scale-band publication. Cancelled runs do not request publication. A merge that starts Coastal Europe, the European bands or the Pacific charts cancels an older run of the same workflow, and so does a manual production run. The new Coastal Europe run also stops the workers of the older one. Weekly runs wait instead. A manual run with an extract ID such as `malta` builds only a pilot and cannot publish. Leave the ID empty for Europe. Manual publication also requires the publish switch on main. The [ten-window workflow](.github/workflows/europe.yml) is manual and cannot update the release.

1. Select shoreline cells using the pinned OpenCPN Full data. A 32-pixel-per-degree Low mask flood-filled from the configured seas suppresses inland lakes, allowing one cell of tolerance for the coarser geometry. The [coastal grid](config/coast-grid.json) pins the intersection with the Geofabrik extract boundaries. Each run freezes the Geofabrik split from two UTC dates earlier, allowing time for regional files to be published. All regional replication timestamps must agree. It checks that all original control windows remain accounted for.
2. Process up to twenty [regional PBFs](https://download.geofabrik.de/) in parallel. For publication, the planner checks the regional catalog first. It skips downloads needed only by regions already complete under the identical plan. It ranks the others by how many missing cells depend on each extract, then by the time that the extract and its largest region need. The plan pins the extract date, the configuration digests and a digest of the generator code under the workflow's push filter. The date is two days before the run. A merge keeps the date of the last build while that build still has most of its extracts. A merge that changes only generator code rebuilds every region. A resume keeps the producer's digest. Each worker resolves member ways before routing complete objects into 0.06° padded windows. Each download keeps retrying refused connections and server errors on its runner for up to 15 minutes, with waits doubling from 30 seconds to 2 minutes. A transfer that stalls below 1 KB/s for 2 minutes is retried. A missing file or one over its size limit fails at once. Only failed downloads move to fresh runners, with up to five attempts per extract. The plan reuses extracts that an earlier build on main routed from the same dated URL with the same routing code, cells, padding and place in the source order. Workers verify the archive digest and bin hashes. All other extracts are downloaded. The last two attempts use native arm64 workers. A missing input still fails publication. The inventory records URLs, PBF replication times, SHA-256 hashes and source-level geometry rejections. Incomplete relations are excluded and reported. The workflow does not splice a broken polygon together from partial extracts.
3. The [release coordinator](.github/workflows/coordinator.yml) checks for new artifacts every 25 seconds between publication batches. It dispatches [read-only workers](.github/workflows/regional.yml) as soon as all inputs for a region are present. The base plan has 511 regions of at most 72 cells, plus the offshore control. The coordinator keeps up to 16 machines busy. It estimates the work of a region from the size of its published charts and gives each free machine a fair share of what is left, so no machine finishes long after the others. Detached jobs use the configuration pinned for their build even if main advances while they wait. Workers receive exact artifact IDs and SHA-256 digests from the coordinator. They download only the assigned cell files, source manifests and complete revision journals of each extract, or the complete archives if that fails. A group shares its basemap, revision inputs and four worker threads across up to eight related regions and 72 cells. Each region keeps its identity and validation report. Actual concurrency depends on available Actions runners. Select the newest revision for each typed OSM identity. A sorted version index in each extract artifact suppresses obsolete copies even if a newer version moved outside the overlapping cell or lost its nautical tags. Each job verifies its cells through the C++ reader and checks all five surface levels. Shared edges are compared across jobs before publication. The validation windows are also used as preview cameras.
4. The coordinator checks the frozen plan, source revisions, tile ownership, preservation counts, pack contents and the five surface levels. It compares shared boundaries with the live catalog. If a boundary changes, neighboring replacements can be published together. Other ready regions proceed. The regional source index records verified coverage after each batch. The final batch includes the European preview.

Production and [manual resumes](.github/workflows/rolling.yml) share one lock from the initial catalog read through the last publication. A resume cannot invalidate a running producer’s skipped extracts or offshore region. The Actions run logs show dispatched worker links and tile counts. A failed generation leaves every successful update live. To resume after correcting a failure, rerun failed input jobs if needed, then dispatch **Publish ready coastal regions** on main with the original **Coastal Europe** run ID. The coordinator checks the producing workflow and pinned plan, skips committed regions for that plan and retries missing work. It takes finished regions from any producer of the last three days that had the identical plan, and routes the extracts that a cancelled producer left out. The coordinator retries failed downloads in the same priority order using the original dated URLs. Up to eight extracts can be in recovery at once, or 16 in a manual resume. Each result frees a slot as soon as it arrives, even if the rest of its batch is still downloading. It verifies the recovery artifact digests before combining inputs. If recovery is exhausted, the log names the missing extracts and counts the regions that require each one. A PR or pilot cannot publish.

Worker artifacts and per-cell evidence are retained for up to seven days. [Hourly cleanup](.github/workflows/cleanup.yml) runs from main and scans the entire repository, including feature branches, pull requests and runs from deleted branches. It logs the number scanned and eligible per branch. The same check runs when the cleanup workflow changes on main and after a band publication run finishes on main. This catches eligible runs if GitHub delays the hourly schedule. It deletes failed and cancelled runs and their artifacts after eight hours without an update. Resume a failed **Coastal Europe** run within that window. Removal of old production runs shares a lock with manual resumes and also defers if a resume is waiting. Ordinary builds can continue during cleanup. Manual runs delete eligible runs by default. Check **Preview only** to list candidates without deleting them. The run title identifies previews and the job summaries report the scan and deletion counts.

Check the remaining work without downloading any packs. The plan uses the same dated extracts and generator digest as production. A new date starts a refresh. The missing tile count measures actual gaps separately from the number of regions awaiting refresh.

```sh
OSEA_GENERATOR_SHA256=$(bash tools/generator-digest.sh) "$OSEA_TRANSLATE" plan plan.json regions.json
curl -fsSL https://github.com/bareboat-necessities/osm-chart-tiles/releases/download/tiles-europe-build-v7/catalog.json -o live.json
"$OSEA_TRANSLATE" remaining regions.json live.json |
  jq '{regions, current: (.done|length), missingTiles, regionsWithGaps: (.gaps|length), priorityInputs, extracts: (.inputs|length)}'
```

To run the same small pilot locally, install the reader and generation dependencies above and use a clean directory for each stage.

```sh
mkdir -p out-coast
bash tools/sources.sh surface cache
"$OSEA_TRANSLATE" plan out-coast/plan.json out-coast/regions.json malta
bash tools/sources.sh extract out-coast/plan.json malta out-coast/malta.osm.pbf
"$OSEA_TRANSLATE" route out-coast/plan.json malta out-coast/malta.osm.pbf out-coast/routed
"$OSEA_TRANSLATE" build out-coast/plan.json 0 cache out-coast/routed out-coast/cells 3
"$OSEA_TRANSLATE" assemble out-coast/plan.json out-coast/cells out-coast/product
build/osea-source-inspect out-coast/product/catalog.json --verify
```

The [European controls](config/europe.json) define validation windows and waterfront distances. Coastal and inland policy versions are independent of the public tile format. Each grid pins the hash of its policy and basemap.

To revise geographic coverage, run `bash tools/sources.sh grid coast cache config/coast-grid.json`. Review changes to the input URLs and grid spans before committing. Each span stores the latitude row, first longitude column and exclusive last column in quarter degrees. The source index hash is independent of the monthly OSM revisions.

Refresh the destination additions with `bash tools/sources.sh grid inland-additions cache config/inland-additions.json`. This assigns every new cell to the padded Geofabrik extracts. Existing river and coast cells keep their owners. The public detail mask is checked separately.

Rebuild the inland selection separately with `bash tools/sources.sh grid inland cache config/inland-grid.json`. The inland selector uses two pinned [Natural Earth](https://www.naturalearthdata.com/) public domain 1:10m layers. Neither river centerlines nor lake polygons from that selection enter the chart. The [additional grid](config/inland-grid.json) excludes every cell already in the coastal plan. The existing source ordinals are kept and the new sources appended.

For a repeat build, save the plan and each original PBF. Pass each saved PBF to `osea-translate route PLAN SOURCE PBF OUTPUT` and compare its hash to the published source inventory. Dated upstream URLs can expire.

## Regional working set

The generator stores its current source index, snapshots and preservation reports in `tiles-europe-build-v7`. It keeps the working packs in separate 15° longitude strips such as `tiles-europe-build-v7-w15`. A later run resumes from these releases and builds all five scale bands. If they do not exist yet, the next **Coastal Europe** run rebuilds every region. Chart clients only need the public catalog and the geographic releases listed above.

Geofabrik refuses some build machines for many minutes. The **Seed private extract cache** workflow therefore stores one day of its extracts in the private container package `bbn-osm-extracts`, shortly before the weekly run of each market or when started by hand. Each market has its own copies and its own record of complete days. A new plan uses the last completely stored day of its market if it is at most ten days old, and the routing jobs read the extracts from the package. A seed run first finishes a day of the last four that is at least half stored. [`tools/extract-cache.py`](tools/extract-cache.py) checks the SHA-256 of every copy. If a copy is missing or damaged, the job downloads the original. The package keeps the last two complete days of each market.

Weekly production reads fresh extracts and resolves revisions across overlapping sources. Workers reuse verified cells when the padded geometry, tags, provenance, generator, configuration and build settings match. They regenerate changed cells and rebuild on missing or damaged cache entries. Separate worker caches last 15 days. To build everything again, for example to measure a full build, start **Coastal Europe** by hand with `clean` enabled. It then reuses no extract, region or cell of another run. Grouping changes can reduce reuse. The publisher still checks the entire snapshot and regenerates scale bands. Repeating the identical plan preserves verified progress. The [publisher](tools/release.sh) compares tile identities and digests, coverage, policy versions and chart metadata with the last verified catalog. If the chart is unchanged it performs **zero release uploads**. A different Git commit, download timestamp, source packaging or benchmark timing alone cannot trigger a release. Worker timings remain in Actions logs.

The scale bands build on six machines. Each takes whole 15° areas and works on all scales at the same time. The publisher uploads the files of three areas at once and moves the catalog last.

When the chart changes, unchanged tiles retain their pack and offset. The coordinator packs only new or changed tiles within each ready batch. It verifies the new bytes and the combined index with the independent C++ reader and uploads missing content hashes with up to three concurrent immutable uploads. The retained slices must match the verified release inventory. The reader option `--catalog-only` checks the index without opening packs. Reused packs may include [unreferenced ranges](docs/format.md). Use the current reader to open these catalogs.

Capacity is checked independently on each release. At 850 existing and staged files, the coordinator removes older, unreferenced, hash-named assets from that release. It protects the active catalog, the proposed catalog and their dependencies. If any release would exceed 1,000 files, publication stops before uploading the batch. The publisher verifies uploaded sizes and hashes, uploads the immutable catalog, then replaces and reads back `catalog.json`. A GitHub asset replacement can leave a brief gap.


Retain the [OSEA data notices](OSEA-NOTICES.md) with redistributed packs. See [source provenance, licenses and use boundaries](docs/data-provenance.md) and [source credits and limitations](docs/model.md) before redistributing data. The code is MIT licensed. The database and the preview have separate attribution requirements.

## Australia and Japan

The [Australian catalog](https://github.com/bareboat-necessities/osm-chart-tiles/releases/download/tiles-australia-catalog-v7/charts.json.zst) and [Japanese catalog](https://github.com/bareboat-necessities/osm-chart-tiles/releases/download/tiles-japan-catalog-v7/charts.json.zst) have separate v7 packs. Each has its own 900 MB limit. Both use the five European scales, shared Approach and Harbor data and the common translation policy for isolated lakes, roads and waterfront buildings.

The [Australian](config/australia) and [Japanese](config/japan) profiles select coastal cells from the Full shoreline near sea-connected water plus named control windows. These include Sydney Harbour, Port Phillip, the Murray mouth, Tokyo Bay, Osaka Bay and Lake Biwa. Broad bands cover the surrounding rectangle. Detail is limited to the frozen footprints and available extracts. These community charts do not establish navigability or safe depth.

The **Pacific OSEA charts** workflow schedules Japan on Mondays and Australia on Fridays at 06:37 UTC. Manual runs and matching pushes still select both countries. It runs separate source, generation and publication jobs for each country. Extracts come from the private cache where it has them. A refused extract download moves to a fresh runner after about a minute, up to four times. If the fifth attempt fails, that country does not build or publish. Six machines generate the cells of each country, and the depth step uses every core of its machine. It verifies the frozen cell inventory, shared edges, complete source snapshot, five views and release packs before updating each catalog pointer. Checking a plan locally replaces `plan.json` and `regions.json` in the working directory. Save any existing copies first. Set `OSEA_TRANSLATE` to the generator executable and run `GITHUB_OUTPUT=/dev/null bash tools/pacific.sh japan plan` or substitute `australia`.

See [Pacific evaluation depth layers](docs/hydro.md#pacific-raster-build) and [source decisions](docs/hydro-rights.md#pacific-review).
