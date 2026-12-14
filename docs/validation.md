# Regional evaluation • December 14, 2026

Run the steps in the README to regenerate the evidence. These numbers describe a local amd64 Debian Trixie run of ce27878. Each hosted generation publishes its own measurements, preservation report, input hashes and previews. Acquisition times and mutable OSM inputs may differ.

## Coverage and preservation

| Window | Candidate OSM objects | Admitted before final clip | Missing references | Tile bytes |
|---|---:|---:|---:|---:|
| Helsinki | 946 | 752 | 10 | 791,822 |
| Stockholm | 767 | 249 | 128 | 196,397 |
| IJmuiden | 946 | 882 | 2 | 83,625 |
| Warnemünde | 689 | 354 | 5 | 114,493 |
| Malchow | 2,573 | 889 | 3 | 124,167 |
| Mirow | 592 | 167 | 2 | 55,266 |
| Venice | 2,904 | 1,120 | 24 | 1,059,718 |
| Monaco | 1,749 | 293 | 3 | 119,651 |
| Bergen | 2,004 | 246 | 11 | 163,739 |
| Norwegian Sea | 0 | 0 | 0 | 783 |

45,732,384 bytes of OSM source, 790,809,140 bytes of global basemap archives and the optional 60 arc-second ETOPO file produced 12 tiles. All 12 replayed byte for byte from the source snapshots. The regional processing stages totaled 70.44 s, excluding transfers, archive installation and shared input verification. Peak generator RSS was 1,566,024 KiB, including mapped file pages.

The independent decoded audit checked 60 partitions, 10 shared edges across levels, 5,398 semantic features with 5,429 fragments, 963 directed links, 19 embedded information records and 4,901 unique owned anchors. The fixture tests exercise cancellation, corrupt blocks, complex attributes, explicit unknowns, source preservation, shoreline distance, half-open ownership, nested holes, clearance semantics and interrupted catalog updates. Native amd64 and arm64 hosted tests include an external consumer of the CMake installation. No physical Raspberry Pi measurements were made.

## Compression

All 222 sections were independently recompressed from identical uncompressed CBOR bytes. 6,125,194 raw bytes became 2,709,661 bytes including headers and indexes, a 2.26× reduction. No trained dictionary was used.

| Zstd level | Frame bytes | Encode s | Median decode ms | Python decoder context | Largest window |
|---|---:|---:|---:|---:|---:|
| 15 | 2,756,973 | 0.46 | 7.69 | 95,968 B | 594,816 B |
| 19 | 2,701,333 | 1.07 | 9.99 | 95,968 B | 594,816 B |
| 22 | 2,700,631 | 1.48 | 9.53 | 95,968 B | 594,816 B |

Level 19 saved 55,640 bytes over 15. Moving to 22 saved another 702 bytes. The 32, 64 and 128 MiB pack targets each produced a single 2,709,661-byte pack. This sample cannot distinguish transport overhead at larger scales. The middle target leaves headroom. Each tile is separately accessible from the local pack.

## Reader

The CLI read all twelve tiles in one process per scale. First read follows a best-effort POSIX_FADV_DONTNEED hint. It is a cold-cache approximation. Warm figures are the median of five subsequent passes. Measurements include parsing and iteration without printing feature payloads. Peak Linux process high-water RSS was 15,016 KiB.

| Scale denominator | Anchors | Decompressed bytes | First ms | Warm ms |
|---|---:|---:|---:|---:|
| Unfiltered | 4,901 | 4,225,565 | 135.61 | 118.20 |
| 6,000 | 4,901 | 4,225,565 | 139.29 | 113.41 |
| 50,000 | 149 | 2,388,226 | 99.46 | 60.32 |
| 500,000 | 1 | 442,252 | 16.38 | 11.77 |
| 3,000,000 | 0 | 428,687 | 17.02 | 11.01 |

The PNG compares 1:6,000, 1:25,000 and 1:150,000 at fixed cameras to isolate threshold effects. Point counts exclude non-point labels and attached equipment. There is no label collision engine. A very sparse overview may hide useful context and requires further tuning.

## Grid and service limits

An earlier trial of the same Helsinki and IJmuiden input windows used four tiles at each step. At 0.125°, 0.25° and 0.5° it took 11.32, 18.30 and 32.46 seconds and produced 535,757, 874,671 and 1,734,115 bytes respectively. The small windows span fewer square degrees of surface at smaller steps. A fixed-area continental comparison is still needed before changing the default.

GitHub [release limits](https://docs.github.com/en/repositories/releasing-projects-on-github/about-releases) permit 1,000 assets with each file below 2 GiB. [Actions limits](https://docs.github.com/en/actions/reference/limits) include 256 matrix jobs and a six-hour hosted job ceiling. The workflow uses two shards at most concurrently with a two-hour generation cap. One coordinator uploads serially. Accounting includes all retained artifacts and proposed uploads. Hash reuse and revalidation allow resumption. Old generations are retained indefinitely in this implementation. Capacity exhaustion blocks further publication before changing the pointer. Garbage collection is deferred.

## Limits of this evaluation

* The plan exercises ten windows. It does not generate continent-wide coverage. The current SQLite ingestion streams each regional source, then keeps admitted geometry and context in memory. A 125,000-candidate guard bounds jobs. Continental builds need regional extraction with complete referenced members, shared neighboring context, a common snapshot and controlled partition assignment. No claim is made that the full continental database fits GitHub Releases.
* The source windows omitted 188 referenced objects or relations. Most Stockholm omissions concerned ferry relations. Missing geometry is reported, never closed at an extract edge. Adjacent windows with overlapping destination tiles must be built as one region with all inputs.
* The final S-101 FC and DCEG are outstanding. A number of objects lack mandatory official values such as mooring buoy shapes, ferry categories, soundings or surrounding depths. The community representation identifies omissions and preserves the original source without guessing.
* SCAMIN is precomputed per regional context. Different independent input windows do not share a continental spatial index. There is no incremental update of dependent geometries. Regenerate a whole affected region. Geometry neighborhoods outside available data can be incomplete.
* The presentation hint depends on model resolution and the hazard inventory. It has no safety meaning. The product lacks measured bathymetry and any guarantee that an area has been surveyed.
