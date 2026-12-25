# European validation

The public grid extends from 45°W to 75°E and 15°N to 75°N. Broad bands preserve the original 18 geographic regions and extend only into additional 15° regions with verified working cells. The generator retains sparse detail
cells, including 49 Atlantic island cells and 56 eastern working cells
previously outside the public envelope. No chart extends north of 75°N. The producer excludes 1,031 historical Arctic cells before routing and keeps region IDs stable across the cutoff. The base production plan has 9,447 regional cells and a separate offshore control.

Every public-band build produces a `v7-validation` CI artifact and the
same JSON in the run summary. Run `bash tools/coverage-report.sh catalog.json`
on the verified catalog to reproduce the counts, pack bytes, ingestion
rejections, and per-band feature fragment counts. Logical view referenced
bytes overlap for bands 4 and 5. Packs and index files are counted apart. Only `downloadBytes` counts each pack once.
A feature split across cells is counted as fragments, not as unique objects.
A source-only or surface-only classification is evidence of processed OSM,
never evidence that a waterway is safe or surveyed.

The catalog's `coverageEvidence` associates the working cell with source
keys, retained feature fragments, and per-cell candidate and missing reference
counts where present. Older working cells have no per-cell rejection counts.
Source-wide ingestion rejections remain in `sourceInventory`. Broad surface
tiles report the number of contributing working cells in `sourceCells`.
Mixed source snapshots and coverage progress remain visible in the catalog. Equal-revision copy disagreements are counted separately for metadata and geometry, and the report flags surface-only cells with three community-data neighbours and missing pinned cells. These indicators warrant investigation and do not establish a missing real-world object.

## Catalog lookup

A deterministic synthetic 10,000-cell fixture expands to 23,337 logical
entries. It compares indexed and linear queries across 2,525 viewports,
including full extents, band transitions, exact boundary contacts, display
reach, and Harbor fallback. A local amd64 run measured 104 ms index build,
26.7 ms indexed queries and 271.3 ms linear queries (10.2× speedup).
The reader library was built with -O0 due to local memory limits and the
test harness with -O1. These are synthetic measurements, not Raspberry Pi
measurements or end-to-end render benchmarks. Both native CI architectures
run the correctness comparison.

## Discovery and supplemental data

`osea-translate discover SNAPSHOT.osm.pbf evidence.json` finds sparse
quarter-degree cells using actual OSM geometry. Use a sorted, dated snapshot
including all referenced members. Explicit boating evidence, named canals of unknown width, channels at least 30 m wide, marinas, and lakes of approximately 5 km² or larger can seed additional inland cells. River names alone cannot seed coverage. Shared OSM nodes can extend discovery along eligible canals or rivers with tagged width of at least 15 m. Streams require explicit boating evidence. The frozen baseline remains intact. See [inland selection](model.md#inland-feature-admission) for the separate feature and display rules.
Seamarks, ferry routes and offshore structures provide maritime evidence.
Discovery never infers survey quality, safe depths or navigability from tags.

Pass one or more evidence files to `tools/sources.sh grid inland CACHE OUTPUT
EVIDENCE...` or the coastal selector. The selector intersects the evidence
with the regional source polygons and retains existing Natural Earth controls. The Discover European waterways workflow scans each pinned Geofabrik source and produces an additive grid artifact. Its manifest records dated source hashes, the reference audit and ingestion rejections for every scan. Regional boundary relations may be incomplete; only successfully assembled geometry can provide evidence. The planner accepts that artifact as `config/inland-additions.json` and groups additional cells separately so existing regional ownership remains stable.

The pinned Atlantic supplement is a SliceOSM extract from 25°–65°N,
45°–10°W, dated 2026-12-17T06:44:13Z. Its archived 285,604-byte PBF
has 26,985 nodes and 706 ways, with 1,868 classified objects and no
ingestion rejections. Reference checks passed. The manifest contains
4,367 geometry-supported cells, of which 4,015 are outside the original
regional inventory. The supplement excludes relations (whose members
may cross the extract boundary), so it does not establish full offshore
thematic coverage and has no implications for navigability. Its SHA-256
is `d6ad0dae8c1202c7ae47682ca48b2b109706b1449172b69001be3f1d76de0914`.
The immutable release download was independently compared to the
validated artifact. The expected grid now includes those new cells.

For cells outside those extracts, run `bash tools/prepare-supplement.sh PLANET.osm.pbf IMMUTABLE_HTTPS_URL OUTPUT_DIRECTORY` on a machine with sufficient disk for the bulk input. Use `--maritime-only` with a dated, dependency-complete regional snapshot to omit inland thematic selection. A caller that has independently verified a regional input lies wholly inside the published envelope may also use `--preclipped` to avoid clipping it twice. For a bounded source that does not retain complete cross-boundary relations, `--omit-relations` conservatively keeps tagged nodes and ways and records that restriction in the manifest. The script selects European features, recursively recovers the original members from the planet, checks references, removes user metadata and creates a dated PBF plus a discovery manifest. Publish that PBF at the indicated immutable HTTPS URL and use the resulting manifest as `config/supplemental.json`. The planner adds it as a separate
source, with SHA-256 and replication date checked before ingestion and
publication. It adds only discovered cells and existing adjacent cells,
retains regional source order, and resolves duplicate object revisions.
Use the same manifest across retries. A supplemental snapshot may be older
than the regional extracts and is reported independently. The regular
monthly pipeline does not currently acquire the full planet itself.

Historical regional evaluation follows. The numbers below were recorded for
a much earlier format and should not be used as current European totals.

# Regional evaluation • December 14, 2026

Run the steps in the README to regenerate the evidence. These numbers describe a local amd64 Debian Trixie run of [d84864d](https://github.com/bareboat-necessities/osm-chart-tiles/commit/d84864d1ddbbad84dd21e2b1825efe671f9b4910). Each hosted generation publishes its own measurements, preservation report, input hashes and previews. Acquisition times and mutable OSM inputs may differ.

## Coverage and preservation

| Window | Candidate OSM objects | Admitted before final clip | Missing references | Tile bytes |
|---|---:|---:|---:|---:|
| Helsinki | 940 | 751 | 5 | 895,796 |
| Stockholm | 766 | 339 | 21 | 237,834 |
| IJmuiden | 946 | 883 | 1 | 97,177 |
| Warnemünde | 686 | 352 | 3 | 114,599 |
| Malchow | 2,573 | 889 | 3 | 124,023 |
| Mirow | 592 | 167 | 1 | 55,784 |
| Venice | 2,908 | 1,101 | 22 | 1,066,371 |
| Monaco | 1,747 | 292 | 2 | 120,131 |
| Bergen | 2,001 | 245 | 9 | 163,797 |
| Norwegian Sea | 0 | 0 | 0 | 783 |

46,938,916 bytes of generator input from OSM, 790,809,140 bytes of global basemap archives and the optional 60 arc-second ETOPO file produced 12 tiles. All 12 replayed byte for byte from the source snapshots. The regional processing stages totaled 91.41 s, excluding transfers, archive installation and shared input verification. Peak generator RSS was 1,567,108 KiB, including mapped file pages.

Before ingestion, the reference filter streamed 158,863,819 bytes of city PBFs. Timings exclude this separate acquisition step. Together with targeted relation snapshots, the additional members reduced missing-reference rejections from 187 to 67 and raised admissions from 4,916 to 5,019 without changing the 13,159 candidates. In Stockholm 98 more ferry routes, two land features and a named water area were retained. Eleven buildings fell outside the shoreline band after the island corrections. Run `osea-translate compare BEFORE.preservation.json AFTER.preservation.json` to review per-region, per-class and per-key changes. Inspect the locked source dates before attributing changes to mapping policy. Examples recovered include the Rialto Bridge, Canale della Giudecca, Mirower Kanal, Port de Cap d’Ail and the Vallisaari nature reserve.

The independent decoded audit checked 60 partitions, 10 shared edges across levels, 5,348 semantic features with 5,382 fragments, 677 directed links, 19 embedded information records and 4,917 unique owned anchors. The fixture tests exercise cancellation, corrupt blocks, complex attributes, explicit unknowns, source preservation, shoreline distance, half-open ownership, nested holes, clearance semantics and interrupted catalog updates. Native amd64 and arm64 hosted tests include an external consumer of the CMake installation. No physical Raspberry Pi measurements were made.

An additional check of the full Venetian Lagoon relation, beyond the published cell, found a missing nested water surface. The corrected assembly has six polygons. An independent GEOS build-area pass over the 1,219 source ways returned the same surface after E7 quantization, with zero symmetric difference. The nested water test runs before clipping.

## Compression

All 228 sections were independently recompressed from identical uncompressed CBOR bytes. 6,520,266 raw bytes became 2,876,295 bytes including headers and indexes, a 2.27× reduction. No trained dictionary was used.

| Zstd level | Frame bytes | Encode s | Median decode ms | Historical decoder context | Largest window |
|---|---:|---:|---:|---:|---:|
| 15 | 2,919,664 | 0.36 | 9.70 | 95,968 B | 594,828 B |
| 19 | 2,867,751 | 1.38 | 10.02 | 95,968 B | 594,828 B |
| 22 | 2,867,290 | 1.88 | 9.41 | 95,968 B | 594,828 B |

Level 19 saved 51,913 bytes over 15. Moving to 22 saved another 461 bytes. The 32, 64 and 128 MiB pack targets each produced a single 2,876,295-byte pack. This sample cannot distinguish transport overhead at larger scales. The middle target leaves headroom. Each tile is separately accessible from the local pack.

## Reader

The CLI read all twelve tiles in one process per scale. First read follows a best-effort POSIX_FADV_DONTNEED hint. It is a cold-cache approximation. Warm figures are the median of five subsequent passes. Measurements include parsing and iteration without printing feature payloads. Peak Linux process high-water RSS was 15,072 KiB.

| Scale denominator | Anchors | Decompressed bytes | First ms | Warm ms |
|---|---:|---:|---:|---:|
| Unfiltered | 4,917 | 4,415,099 | 163.32 | 141.14 |
| 6,000 | 4,917 | 4,415,099 | 151.70 | 121.91 |
| 50,000 | 156 | 2,474,201 | 70.38 | 63.23 |
| 500,000 | 1 | 485,628 | 18.45 | 17.11 |
| 3,000,000 | 0 | 487,744 | 20.42 | 12.38 |

The PNG compares 1:6,000, 1:25,000 and 1:150,000 at fixed cameras to isolate threshold effects. Point counts exclude non-point labels and attached equipment. There is no label collision engine. A very sparse overview may hide useful context and requires further tuning.

## Grid and service limits

The original fixed-area comparison used the retired generator at commit `7336b4d`. The test composes each region once on the envelope of the half-degree cells, then clips and encodes that same surface and feature set at all three steps. Each trial reads the original sample viewport at 1:25,000 using the standalone reader. View bytes sum the lengths of directly intersecting tiles. Decoded bytes reflect just the selected frames. Owners count anchors inside the camera rectangle. These measurements exclude network transfers, adjacent symbol buffers and pack caching.

| Region | Step | Tiles | All bytes | Encode s | View bytes | Decoded bytes | Owners |
|---|---:|---:|---:|---:|---:|---:|---:|
| Monaco | 0.125° | 16 | 195,335 | 0.48 | 74,756 | 35,991 | 5 |
| Monaco | 0.25° | 4 | 183,941 | 0.44 | 120,338 | 134,488 | 5 |
| Monaco | 0.5° | 1 | 179,213 | 0.45 | 179,213 | 236,496 | 5 |
| IJmuiden | 0.125° | 32 | 150,032 | 0.71 | 91,321 | 59,661 | 13 |
| IJmuiden | 0.25° | 8 | 125,206 | 0.34 | 97,156 | 71,184 | 13 |
| IJmuiden | 0.5° | 2 | 117,907 | 0.31 | 117,907 | 107,382 | 13 |
| Helsinki | 0.125° | 32 | 1,805,340 | 6.15 | 559,608 | 727,021 | 146 |
| Helsinki | 0.25° | 8 | 1,750,653 | 5.10 | 893,977 | 1,345,539 | 146 |
| Helsinki | 0.5° | 2 | 1,734,599 | 6.73 | 1,734,599 | 2,919,754 | 146 |

The 0.25° grid keeps a quarter of the file count of 0.125° and cuts the Helsinki view's decoded bytes by more than half compared with 0.5°. The visible anchor identities matched across all three trials for each region. These are sparse regional extracts, so a continental trial remains necessary.

GitHub [release limits](https://docs.github.com/en/repositories/releasing-projects-on-github/about-releases) permit 1,000 assets with each file below 2 GiB. [Actions limits](https://docs.github.com/en/actions/reference/limits) include 256 matrix jobs and a six-hour hosted job ceiling. The monthly workflow allows ten extract jobs and sixteen regional workers. The working index permits three concurrent immutable uploads, and chart releases receive batches of 32 files. All workflows share one [hourly API allowance](https://docs.github.com/en/rest/using-the-rest-api/rate-limits-for-the-rest-api), and every uploaded file uses a request. A publisher waits for the reset when the allowance runs low, for up to its five-hour job limit. Uploaded files stay in place, so rerunning the job continues from there. The coordinator stops scheduling after 330 minutes and reports missing regions for resumption. Each release has its own inventory. The publisher checks all affected releases before uploading, including the immutable and stable catalogs. It prunes unreferenced hash-named files in a release at 850 projected assets, protects the active and proposed datasets and refuses a projected count above 1,000. The publication fixture covers adjacent areas across Greenwich, incremental reuse, a full region, corrupt downloads and rejected locations.


## Earlier hosted release and recovery test

[The second hosted build](https://github.com/bareboat-necessities/osm-chart-tiles/actions/runs/49383602738) processed 45,732,389 input OSM bytes in a combined 62.24 s of regional work, with peak RSS 1,604,792 KiB. The downloaded pack matched the local build byte for byte. All 60 decoded surface partitions, 10 shared edges and 677 directed links passed the audit. Unfiltered first and warm passes took 82.61 and 80.32 ms, versus 12.73 and 7.62 ms at 1:500,000. Peak reader RSS was 17,560 KiB.

The original preview had 18 assets after two generations. The second reused six frozen snapshots. Its immutable catalog matched the stable catalog. With a simulated unreadable stable catalog, a fresh pack-only installation retrieved the live previous catalog and validated all twelve prior tiles.

## Limits of this evaluation

* The plan exercises ten windows. It does not generate continent-wide coverage. The original SQLite ingestion streamed each regional source, then kept admitted geometry and context in memory. A 125,000-candidate guard bounded those jobs. Continental builds need regional extraction with complete referenced members, shared neighboring context, a common snapshot and controlled partition assignment. No claim is made that the full continental database fits GitHub Releases.
* The converter rejected 67 candidates with missing references, including long ferry routes, the Pelagos sanctuary and some German waterways. Missing geometry is reported, never closed at an extract edge. Adjacent windows with overlapping destination tiles must be built as one region with all inputs.
* The final S-101 FC and DCEG are outstanding. A number of objects lack mandatory official values such as ferry categories, soundings or surrounding depths. The community representation identifies omissions and preserves the original source without guessing.
* SCAMIN is precomputed per regional context. Different independent input windows do not share a continental spatial index. There is no incremental update of dependent geometries. Regenerate a whole affected region. Geometry neighborhoods outside available data can be incomplete.
* The presentation hint depends on model resolution and the hazard inventory. It has no safety meaning. The product lacks measured bathymetry and any guarantee that an area has been surveyed.


## Progressive publication and Venice Lagoon

A local replay of the 12 December 2026 Geofabrik split from Actions run 49407018441 used the original 12-tile release as its baseline. Adding Asturias, Cantabria and their shared cells produced 23, 28 and 31 active tiles respectively. The independent reader verified each combined catalog. Replaying Asturias alone changed zero tiles.

The Venice cell at 12.25–12.50° E, 45.25–45.50° N used the routed nord-est extract with regional policy 3. The Venezia island relation r4817103 has no holes. Applying that polygon over all water erased the Grand Canal w173196996 and other mapped canals. The overlay now keeps complete smaller water polygons in an island and smaller islands in those waters, comparing source areas before clipping. The five-level audit and reader verification passed. At 1:25,000 this cell returns 6,268 building footprints and 607 features with structured names. These are query counts, not simultaneous text labels. The independent preview selects labels at owned anchors with collision checks.

## Native translator comparison

Local amd64, cached inputs, three build workers, Zstandard 19 for both versions. The reference is commit `7336b4d`. Times are single wall-clock observations in seconds, excluding downloads. Each sample used the same PBF and cell list before and after. The Helsinki sample is a BBBike extract and the Malta sample a Geofabrik split from December 12, 2026.

| Sample | Previous route + build | C++ route + build | Previous / current distinct OSM IDs | Geographic names at 1:100,000 |
|---|---:|---:|---:|---:|
| Malta, 4 cells | 9.47 + 12.42 | 1.06 + 6.98 | 5,473 / 7,631 | 38 / 168 |
| Helsinki, 2 cells | 55.10 + 21.40 | 4.69 + 14.88 | 15,029 / 23,521 | 39 / 574 |

The identity comparison used unfiltered reader dumps, collapsing components and fragments by typed OSM ID. All previously retained non-building IDs survived in both samples. Nine ordinary building IDs dropped around the recalculated shoreline threshold. Counts at scale measure distinct owner anchors with geographic names before renderer collision suppression.

A separate 135-cell Ladoga and Neva exercise used only the 661,437,979-byte Geofabrik northwestern district PBF dated 261212. Production adds Finland where the padded plan requires it. The single-source run is a diagnostic, unsuitable for publishing. The source comparison used tagged nodes strictly inside decoded lake relation 21149039 and river relation 2599821. It examined seamarks, waterway, landform, structure, leisure, historic, access, hazard, emergency, service and place tags. Of 414 matching nodes inside Ladoga, the initial C++ pass kept 333 and the revised pass kept 405. Of 30 inside the Neva it kept 19 and then 22. The remaining sampled omissions include benches, a restaurant, a café, surveillance cameras and land-oriented points. This is a point sample, not a completeness estimate for ways, relations or all Europe.

A separate way check joined source OSM IDs to the unfiltered reader dump. It tested selected tagged ways whose paths intersected the decoded water polygons, including their boundaries. The sample window for the first vertex was 29–34° E and 59–63° N. It excluded 230 Ladoga and 33 Neva administrative boundaries. Before adding cable crossings, the only other missing IDs in this sample were ways 508689420, 824088644 and 824088645 on the Валаам - Ляскеля route. Each has `power=cable` and `layer=-1` with a source note questioning its course. The translator keeps those notes and leaves vertical placement unspecified.

| Selected ways | Matched source IDs | Piers | Ferry routes | Ways tagged bridge |
|---|---:|---:|---:|---:|
| Ladoga | 3,083 / 3,083 | 671 | 23 | 37 |
| Neva | 282 / 282 | 101 | 6 | 64 |

These counts compare identities. They cannot establish the accuracy of every coordinate, the completeness of the underlying map or the number of objects visible at any particular scale.

The 10–20 minute continental target is unverified. It depends on upstream throughput, Actions scheduling, worker resources, shared-edge checks and release staging. None of these local measurements represents a Raspberry Pi.

## Channel intersection performance on the runner library

The first production build at `2033061` exposed a difference between GEOS versions. With the Ubuntu 24.04 GEOS 3.12.1 libraries, an untyped collection of channels made the intersection predicate expensive even for a point unrelated to any channel. GEOS can prepare a segment index when it receives those same lines as a MultiLineString.

Local amd64 replay using those Ubuntu libraries, the two cached Helsinki cells, three threads and Zstandard 19 took 15.59 seconds for the build stage with typed channels. The previous build exceeded a 240-second time limit with other work running on the same host. This is a timeout observation, not a precise speed ratio. Both new tiles matched the baseline built on GEOS 3.13.1 byte for byte. The four Malta cells were identical before and after on 3.12.1. All five test suites passed on both versions. The timings exclude extraction and downloads.
