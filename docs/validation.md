# Regional evaluation • December 14, 2026

Run the steps in the README to regenerate the evidence. These numbers describe a local amd64 Debian Trixie run of [e4656c8](https://github.com/bareboat-necessities/osm-chart-tiles/commit/e4656c8011d8d2d405537a9f2049b66c6113c6ba). Each hosted generation publishes its own measurements, preservation report, input hashes and previews. Acquisition times and mutable OSM inputs may differ.

## Coverage and preservation

| Window | Candidate OSM objects | Admitted before final clip | Missing references | Tile bytes |
|---|---:|---:|---:|---:|
| Helsinki | 940 | 751 | 5 | 895,796 |
| Stockholm | 766 | 339 | 21 | 237,834 |
| IJmuiden | 946 | 883 | 1 | 97,177 |
| Warnemünde | 686 | 352 | 3 | 114,599 |
| Malchow | 2,573 | 889 | 3 | 124,023 |
| Mirow | 592 | 167 | 1 | 55,784 |
| Venice | 2,908 | 1,101 | 22 | 1,060,887 |
| Monaco | 1,747 | 292 | 2 | 120,131 |
| Bergen | 2,001 | 245 | 9 | 163,797 |
| Norwegian Sea | 0 | 0 | 0 | 783 |

46,937,770 bytes of generator input from OSM, 790,809,140 bytes of global basemap archives and the optional 60 arc-second ETOPO file produced 12 tiles. All 12 replayed byte for byte from the source snapshots. The regional processing stages totaled 82.63 s, excluding transfers, archive installation and shared input verification. Peak generator RSS was 1,569,120 KiB, including mapped file pages.

Before ingestion, the reference filter streamed 158,863,819 bytes of city PBFs. Timings exclude this separate acquisition step. Together with targeted relation snapshots, the additional members reduced missing-reference rejections from 187 to 67 and raised admissions from 4,916 to 5,019 without changing the 13,159 candidates. The geometry corrections also changed some shoreline-building eligibility. Examples recovered include the Rialto Bridge, Canale della Giudecca, Mirower Kanal, Port de Cap d’Ail and the Vallisaari nature reserve.

The independent decoded audit checked 60 partitions, 10 shared edges across levels, 5,348 semantic features with 5,382 fragments, 677 directed links, 19 embedded information records and 4,917 unique owned anchors. The fixture tests exercise cancellation, corrupt blocks, complex attributes, explicit unknowns, source preservation, shoreline distance, half-open ownership, nested holes, clearance semantics and interrupted catalog updates. Native amd64 and arm64 hosted tests include an external consumer of the CMake installation. No physical Raspberry Pi measurements were made.

An additional check of the full Venetian Lagoon relation, beyond the published cell, found a missing nested water surface. The corrected assembly has six polygons. An independent GEOS build-area pass over the 1,219 source ways returned the same surface after E7 quantization, with zero symmetric difference. The nested water test runs before clipping.

## Compression

All 228 sections were independently recompressed from identical uncompressed CBOR bytes. 6,520,266 raw bytes became 2,870,811 bytes including headers and indexes, a 2.27× reduction. No trained dictionary was used.

| Zstd level | Frame bytes | Encode s | Median decode ms | Python decoder context | Largest window |
|---|---:|---:|---:|---:|---:|
| 15 | 2,920,226 | 0.65 | 6.59 | 95,968 B | 594,828 B |
| 19 | 2,862,267 | 1.74 | 12.95 | 95,968 B | 594,828 B |
| 22 | 2,861,543 | 2.50 | 13.05 | 95,968 B | 594,828 B |

Level 19 saved 57,959 bytes over 15. Moving to 22 saved another 724 bytes. The 32, 64 and 128 MiB pack targets each produced a single 2,870,811-byte pack. This sample cannot distinguish transport overhead at larger scales. The middle target leaves headroom. Each tile is separately accessible from the local pack.

## Reader

The CLI read all twelve tiles in one process per scale. First read follows a best-effort POSIX_FADV_DONTNEED hint. It is a cold-cache approximation. Warm figures are the median of five subsequent passes. Measurements include parsing and iteration without printing feature payloads. Peak Linux process high-water RSS was 15,072 KiB.

| Scale denominator | Anchors | Decompressed bytes | First ms | Warm ms |
|---|---:|---:|---:|---:|
| Unfiltered | 4,917 | 4,415,111 | 196.49 | 156.65 |
| 6,000 | 4,917 | 4,415,111 | 163.62 | 158.55 |
| 50,000 | 156 | 2,474,189 | 92.71 | 86.94 |
| 500,000 | 1 | 485,616 | 29.81 | 13.69 |
| 3,000,000 | 0 | 487,744 | 29.02 | 13.92 |

The PNG compares 1:6,000, 1:25,000 and 1:150,000 at fixed cameras to isolate threshold effects. Point counts exclude non-point labels and attached equipment. There is no label collision engine. A very sparse overview may hide useful context and requires further tuning.

## Grid and service limits

An earlier trial of the same Helsinki and IJmuiden input windows used four tiles at each step. At 0.125°, 0.25° and 0.5° it took 11.32, 18.30 and 32.46 seconds and produced 535,757, 874,671 and 1,734,115 bytes respectively. The small windows span fewer square degrees of surface at smaller steps. A fixed-area continental comparison is still needed before changing the default.

GitHub [release limits](https://docs.github.com/en/repositories/releasing-projects-on-github/about-releases) permit 1,000 assets with each file below 2 GiB. [Actions limits](https://docs.github.com/en/actions/reference/limits) include 256 matrix jobs and a six-hour hosted job ceiling. The workflow uses two shards at most concurrently with a two-hour generation cap. One coordinator uploads serially. Accounting includes all retained artifacts and proposed uploads. Hash reuse and revalidation allow resumption. Old generations are retained indefinitely in this implementation. Capacity exhaustion blocks further publication before changing the pointer. Garbage collection is deferred.

## Earlier hosted release and recovery test

[The second hosted build](https://github.com/bareboat-necessities/osm-chart-tiles/actions/runs/49383602738) processed 45,732,389 input OSM bytes in a combined 62.24 s of regional work, with peak RSS 1,604,792 KiB. The downloaded pack matched the local build byte for byte. All 60 decoded surface partitions, 10 shared edges and 677 directed links passed the audit. Unfiltered first and warm passes took 82.61 and 80.32 ms, versus 12.73 and 7.62 ms at 1:500,000. Peak reader RSS was 17,560 KiB.

The [fixed release](https://github.com/bareboat-necessities/osm-chart-tiles/releases/tag/tiles-europe-v1) had 18 assets after two generations. The second reused six frozen snapshots. Its [immutable catalog](https://github.com/bareboat-necessities/osm-chart-tiles/releases/download/tiles-europe-v1/6e5859f20ca0511275dfe84585391ed44cfe0ba99e3e6f299759ecdd4a5af920.catalog.json) matched the stable catalog. With a simulated unreadable stable catalog, a fresh pack-only installation retrieved the live previous catalog and validated all twelve prior tiles.

## Limits of this evaluation

* The plan exercises ten windows. It does not generate continent-wide coverage. The current SQLite ingestion streams each regional source, then keeps admitted geometry and context in memory. A 125,000-candidate guard bounds jobs. Continental builds need regional extraction with complete referenced members, shared neighboring context, a common snapshot and controlled partition assignment. No claim is made that the full continental database fits GitHub Releases.
* The converter rejected 67 candidates with missing references, including long ferry routes, the Pelagos sanctuary and some German waterways. Missing geometry is reported, never closed at an extract edge. Adjacent windows with overlapping destination tiles must be built as one region with all inputs.
* The final S-101 FC and DCEG are outstanding. A number of objects lack mandatory official values such as ferry categories, soundings or surrounding depths. The community representation identifies omissions and preserves the original source without guessing.
* SCAMIN is precomputed per regional context. Different independent input windows do not share a continental spatial index. There is no incremental update of dependent geometries. Regenerate a whole affected region. Geometry neighborhoods outside available data can be incomplete.
* The presentation hint depends on model resolution and the hazard inventory. It has no safety meaning. The product lacks measured bathymetry and any guarantee that an area has been surveyed.
