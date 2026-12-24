# OSEA 6 hydrographic experiments

Evaluation only. The geographic base treats water as unsurveyed. The pinned HE622 historical MSL contours and approved regional contextual bathymetry sources are eligible for the European public supplement, subject to their reviewed footprints and attribution. See the [source rights review](hydro-rights.md). Mixed-source RWS Inland ENC, archived BSH nautical vectors and Sylt point experiments remain separate from publication.

## Reproduce

Build with OSEA_GENERATOR=ON. Use Python 3.11+ for acquisition and Shapely 2 for comparison.

```sh
python tools/acquire-rws.py /tmp/sources
mkdir -p /tmp/rws
for file in /tmp/sources/*.zip; do unzip -oq "$file" -d /tmp/rws; done
build/generator/osea-hydro /tmp/rws /tmp/private-blocks
python tools/fnc-benchmark.py catalog.json de.zip nl.zip
```

Download the FNC archives from https://freenauticalchart.net/download/ for comparison only. The benchmark reads SENC 200 records, subtracts exclusions and tests positive-area intersection. Percentages measure planar chart footprint within each window. Counts and ZIP bytes are for complete selected cells. Display reach includes nominal OSEA owners. No estimate of surveyed water coverage is implied.

## December 21, 2026 Linux amd64

[Baseline](fnc-baseline.json) records the pre-change European product and the two FNC downloads. Japan measured 84,165,998 pack bytes plus 481,541 catalog bytes and Australia 79,292,391 plus 1,030,499. The Cuxhaven detail request returned 206 with bytes 15005150–15219020 of 33470175, verified against the catalog SHA-256, in 5.86 s via curl including redirects.

Rijkswaterstaat exchange sets were acquired via https://www.vaarweginformatie.nl/frp/api/webcontent/downloads?pageId=infra/enc using the service settings and these file IDs.

| Area | Edition label | ID | Bytes | SHA-256 |
|---|---|---:|---:|---|
| Waddenzee | 2026 week 51 | 4857759746 | 26424105 | be2e64e016f2fa096614723ccd96a230ffab1e356676a41892fda31b6567b318 |
| Zeeland | 2026 week 52 | 4859770947 | 48497103 | 005f9a6fdc1632c0e693836343cfb7f4a139bd78d1dac8f4c2e279a3fcca97d7 |

GDAL applied corrections across 81 base cells. Source-order delta streams required 5,545,735 bytes. Morton ordering required 4,887,387 bytes for 861,148 charted soundings (5.68 bytes each including block metadata). The initial geometry and coverage blocks required 96,632,666 bytes including 65,233 depth areas and 65,124 contours. Every block was decoded and compared against the normalized input. These are private engineering blocks. They exclude catalog costs and geographic retile overhead. FNC NL differs by 31 soundings and uses a different source snapshot. Total product compression cannot be inferred from these measurements.

Each checksummed Zstandard frame contains OH, byte 6, length-prefixed CBOR source metadata, point count and three signed delta streams (E7 longitude, E7 latitude, depth in source increments). Integers use unsigned little-endian base 128 with ZigZag for negative deltas. Shapes carry CBOR attributes, packed path count and polygon bit, then counted vertex lists. Zero defines a new directed segment by endpoint delta. Code 1 continues a sequence of directed segment IDs within the path, incrementing forward or decrementing in reverse. Codes of 2 or more select a one-based segment index and reversal bit. Segment references are local to a block. No triangles are stored.

The original DSID, sounding datum code, depth multiplier, group attributes and survey metadata layers remain separate. Product dates are not survey dates. Survey linkage, coverage clipping, cross-cell deduplication and automated release clearance remain outstanding.

## Source restrictions

The [source review](hydro-rights.md) distinguishes the EU Inland ENC open-data requirement from rights to every integrated feature and separates BSH nautical vectors from its INSPIRE grids. Do not redistribute mixed-source RWS Inland ENC inputs or derived blocks. The separately licensed BSH 50 m grids supply modeled DHHN2016 contours and areas in German waters. No generalized terrain is converted to soundings.

## Complete European geography candidate

The [four-part native build](https://github.com/bareboat-necessities/osm-chart-tiles/actions/runs/50872422725) verified the 13,490-cell frozen source grid. It rebuilt all five views from producer inputs, checked the full release floor and reported zero missing required cells. A second join of the four downloaded partitions reproduced catalog SHA-256 `40db9aec2394d70e4921383715a97f6f2de1d294a0103546246ed2e065628f9a`. This candidate uses the frozen snapshot, not a fresh OSM download. The public writer still requires an up-to-date production source snapshot.

| Product | Geographic packs | Catalog | Supplement packs | Total bytes |
| --- | ---: | ---: | ---: | ---: |
| Prior public baseline | 810,586,629 | 5,670,416 | 0 | 816,257,045 |
| v6 geography | 810,590,182 | 5,670,416 | 0 | 816,260,598 |
| v6 with Helgoland only | 810,590,182 | 5,671,255 | 260,941 | 816,522,378 |
| v6 with Helgoland and Sylt contours | 810,590,182 | 5,672,225 | 2,301,160 | 818,563,567 |
| Private evaluation with both grids and RWS | 810,590,182 | 5,677,422 | 62,214,657 | 878,482,261 |

[Full-footprint FNC comparisons](fnc-europe.json) supersede the smaller geography experiment below. The full set contained 10,244 physical tiles, 19,281 logical views and 105 geographic packs. The private run contained 38 RWS and three HE622 supplemental cells. The `complete` flag covers geography only. Different source content precludes inferring an equivalent-coverage compression ratio.

The European join verifies both HE622 source digests, produces three contour packs and adds their references to the shared Harbor/Approach cells. The writer includes the new immutable objects in its verified release inventory before moving the catalog pointer. The separate modeled-depth join accepts only the approved European registry entries within their configured footprints; unreviewed, local-only and restricted references are rejected. The historical-survey attachment command takes a clean catalog and two pinned rasters, never a user-supplied depth pack.

```sh
curl -fL https://download.pangaea.de/dataset/972153/files/HE622_MBES_Sylt_50cm.tif -o Sylt.tif
build/generator/osea-helgoland he622.tif --attach charts/catalog.json Sylt.tif
```

For a private RWS experiment using a separate fresh directory of normalized Dutch blocks, keep the geographic packs and HE622 packs beside the public catalog. Use the following command to generate a private index and depth files without copying the geographic packs. Keep public inputs unchanged. To test in a separate offline cache, use the private catalog and both sets of immutable packs.

```sh
build/generator/osea-hydro-tiles normalized-rws charts/catalog.json private-depth --supplements-only
```

## Private geographic candidate

Run `build/generator/osea-hydro-tiles /tmp/private-blocks base/catalog.json private` against a freshly generated v6 base. Use a new destination. The tool clips features to quarter-degree cells and assigns points with half-open bounds. Each physical detail row can reference an independent SHA-256 and byte size under `depth`. Both views share the same immutable `<sha256>.depth.pack`. Each payload is a series of varint lengths followed by individually checksummed blocks. The local evaluation marker prevents release. Do not copy the private files to a public service.

[Candidate measurements](fnc-candidate.json) use 72 available working cells selected within one grid step in each direction of the benchmark windows. They were rebuilt through the native bands command using the pinned Natural Earth and OSMSHP inputs. The 259 physical geographic slices expose 329 logical charts. The debug generator took 165.04 s, including verification. There were 50,229,414 geographic pack bytes, 51,299,490 depth pack bytes in 24 detail cells and a 289,315-byte catalog. The BBN model verifier decoded all 329 charts. The catalog is explicitly incomplete. Broad sheets only receive thematic input from these selected cells, so the smaller geographic byte counts cannot be used to claim savings relative to a full product. The initial test used Rijkswaterstaat data alone. The Helgoland section below describes the subsequent grid pilot. German waters without such input retain the unknown-depth surface.

The geometry importer retains source polygons and rings without simplification. Adjacent blocks can repeat boundary segments. Spatial tiling can increase the number of shape records. The import does not yet reconcile overlapping source cells, survey metadata boundaries or mixed vertical datums. Do not interpret charted values as measured observations at the time of acquisition.

## German survey benchmark

Cysewski, Marius, Michael Streßer, Jan Bödewadt, Peter Perthun, Ruben Carrasco and Jochen Horstmann (2019). [Single beam bathymetry transects at the West coast of Sylt from Sep 22–26 2016](https://doi.org/10.1594/PANGAEA.898407). PANGAEA, published 2019-02-14. [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). Attribute the authors, link the license and source and describe modifications when sharing adaptations. This test groups and reorders points and delta encodes their observations. No endorsement is implied.

The September 2016 survey covers a small area near Bunker Hill on Sylt, between 8.230175 and 8.279991 E and 54.763105 and 54.806815 N. The source describes postprocessed, quality-checked single-beam observations relative to Normal Null on EGG97. The vertical reference is distinct from LAT. A centimetre depth increment says nothing about accuracy. No current correction or navigational assurance is available. Keep this historical research dataset separate from the charted-depth layer.

```sh
curl -fL 'https://doi.pangaea.de/10.1594/PANGAEA.898407?format=textfile' -o sylt.tsv
build/generator/osea-sylt sylt.tsv
```

On December 21, 2026 the download was 40,039,277 bytes with SHA-256 0644b5c4e92f44657342fa502b59e0b4a936f98cb888ae180fb7d36c063281b1. The benchmark checks the source digest first. It uses independent groups of up to 4,096 observations within a survey day. The exact variant stores longitude and latitude residuals, projected eastings and northings at centimetre precision, and timestamps to the millisecond in the group metadata. It verifies each stream after decoding.

| 537,586 observations | Track order | Morton order |
|---|---:|---:|
| E7 coordinates and centimetre depths only, including headers | 511,235 | 717,087 |
| All numeric fields and timestamps, including headers | 1,698,483 | 2,298,492 |
| All fields, bytes per observation | 3.16 | 4.28 |

Keeping original order preserves along-track continuity and improves compression for these dense survey lines. The Dutch chart soundings benefit from spatial sorting instead. This German result measures blocks before geographic packing and does not represent full German coastal coverage or FNC-equivalent chart data.


## Boundary compression and source verification

The first import batched 256 consecutive shapes. Isolating classes by recompressing each initial block separately yielded 58,626,209 bytes for 65,233 depth areas, about 899 bytes per area, and 34,173,036 bytes for 65,124 contours. The area rings used 17,891,045 vertices and reused 7,352,700 of 17,792,874 segments. These estimates include block headers and cannot be added to predict packed size.

Keeping the initial grouping and introducing consecutive directed references reduced combined geometry and coverage to 77,149,035 bytes. The generator now buckets whole features by the first vertex in a 0.05° grid within each input cell. It flushes groups before adding a shape that would exceed 250,000 vertices or 8,192 shapes. Rings stay intact. This brought combined geometry and coverage to 57,338,772 bytes and reduced the private retiled supplement from 84,958,097 to 51,299,490 bytes. The normalized multiset of 159,037 source shapes and sounding groups matched before and after regrouping, including attributes, coordinate order inside paths and source metadata.

Linux amd64 with GCC -O3 took 18.91 seconds and 91,120 KiB peak RSS for the 81 corrected cells including encode, decode and comparison. Retiling against the partial base took 17.67 seconds and 114,464 KiB peak RSS. Both figures exclude source acquisition. Grouping uses a feature's first vertex only for compression locality. Spatial ownership remains a separate clipping step.

## Helgoland research contour pilot

Keller, Mareike, Jochen Mohrmann, Julian B Stauffer and Sophie Baban (2025). [Multibeam bathymetry processed data (KONGSBERG EM712 working area dataset) of RV HEINCKE during cruise HE622, ‘Tiefe Rinne’ at Heligoland, North Sea](https://doi.org/10.1594/PANGAEA.972152). PANGAEA, published 2025-01-06, [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). Retain credit, links and notice of changes with any derivative. This is a processed historical survey grid with unknown current accuracy. It is unsuitable for navigation.

The source describes a June 6–20, 2023 cruise. Acquisition on 2026-12-21 yielded 4,538,912 bytes, SHA-256 3979daa7f27f9d303a8cd4aa368c78e7f90c291a8584ba2993740a72639bfea2. The generator verifies the exact file and projection, respects its no-data mask, interpolates 1 m contours on the 2 m multibeam grid, converts negative elevations to positive depths relative to mean sea level, and transforms EPSG:32632 coordinates to WGS84 E7. It produces no soundings or depth areas. The source grid covers only a small part of the Helgoland benchmark window. The source and datum are carried by the optional catalog entry and block. The retiler rejects multiple origins in a single depth pack.

```sh
curl -fL https://download.pangaea.de/dataset/972152/files/HE622_MBES_TiefeRinne_2m.tif -o he622.tif
build/generator/osea-helgoland he622.tif /tmp/private-blocks/HE622.oh6
build/generator/osea-hydro-tiles /tmp/private-blocks base/catalog.json with-helgoland
```

The standalone block contains 3,510 contours and 85,538 vertices in 260,938 bytes. After including this pilot the updated [candidate measurements](fnc-candidate.json) cover 25 supplemental cells with 51,560,431 bytes of depth packs, 50,229,414 geographic bytes and a 290,344-byte catalog. Source-specific credit and datum fields are now mandatory for any supplement. Dutch exchange sets remain private. German waters outside the grid have no German hydrographic input in this test.

## Optional German point soundings

The build option `OSEA_GERMAN_SOUNDINGS` defaults to `OFF`. German research points were previously benchmark-only. It controls point export and pack inclusion independently of the German MSL contours and Dutch exchange sets. The disabled packer ignores Sylt blocks even if they remain in a work directory. The benchmark still runs without an output directory.

```sh
cmake -S . -B build -DOSEA_GENERATOR=ON -DOSEA_GERMAN_SOUNDINGS=ON
cmake --build build --target osea-sylt osea-hydro-tiles
build/generator/osea-sylt sylt.tsv /tmp/private-blocks
build/generator/osea-hydro-tiles /tmp/private-blocks base/catalog.json private-points
```

The pinned 2016 single-beam survey is historical. Survey day, source, restrictions, licence, original coordinate residuals and timestamps stay with each group. The point-only packs are geographically independent of the Helgoland grid. Their datum is Normal Null on EGG97. Never add these observations to the MSL contour block. Only the eastern of two Sylt source cells is present in the partial candidate. The western cell is omitted from the test footprint, not from the source import.

Reconfigure with `-DOSEA_GERMAN_SOUNDINGS=OFF`, rebuild and run the packer into a new directory to omit the point source. Changing this option has no effect on public geographic generation, published historic releases or point soundings in other countries.

The mixed-directory check produced 26 evaluation packs when enabled. The added eastern Sylt pack held 480,641 observations in 1,516,051 bytes. Disabling the option on the same inputs produced 25 packs and a catalog byte-identical to the run without any Sylt input.

## Sylt contour coverage

Keller, Mareike, Jochen Mohrmann, Julian B Stauffer and Sophie Baban (2025). [HE622 Sylt multibeam bathymetry](https://doi.org/10.1594/PANGAEA.972153). PANGAEA, [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). Acquired 2026-12-21, 56,227,292 bytes, SHA-256 ce7afa55fb21ad10c131efb714e574ac2b8725939af57c465df1c9c7ec90458c. The June 14–15, 2023 grid has 0.5 m spacing. The same projection, sign conversion, 1 m contour interval and historical MSL restrictions as Helgoland apply. No current corrections or accuracy claim. Unsuitable for navigation.

Splitting paths at 8°E produced 93,165 paths across two cells. Grouping nearby paths by depth kept every decoded coordinate and attribute, with 32 matching depth/latitude pairs at the seam and zero unmatched endpoints. The Sylt payload fell from 2,236,117 to 2,040,219 bytes and 1,624 groups. The point option has no effect on these contours.

## Pacific raster build

From the repository root, after the normal geography build, run

```sh
cmake -S . -B build -DOSEA_GENERATOR=ON
cmake --build build --target osea-bathymetry
/usr/bin/python3 tools/bathymetry.py japan charts/catalog.json --exe build/generator/osea-bathymetry
python3 tools/check-depth.py japan charts/catalog.json --files
```

Use australia for the other market. Start with a clean geographic catalog.
Acquisition requires curl, Python 3.11+, NumPy and GDAL Python bindings.
Use --cache to select local storage and --refresh to ignore cached inputs
and derived blocks. Never check raw files into Git. Source order determines
ownership within each band. The first reviewed footprint owns its overlap.
Interior NoData remains unknown. The sampler uses an aligned halo, nearest
neighbors and per-source levels. The GDAL line and polygon passes feed
the same OH6 reversible edges and Zstandard stream. No points are generated.
No vector shoreline mask or TID-based local confidence is applied yet.
Small islands and mixed-source seams need visual review before release.

Set any of OSEA_ENABLE_BATHYMETRY, OSEA_ENABLE_DEPTH_CONTOURS,
OSEA_ENABLE_DEPTH_AREAS, OSEA_ENABLE_AU_AUSBATHYTOPO,
OSEA_ENABLE_AU_AUSSEABED, OSEA_ENABLE_AU_IMAS_COMPOSITE, OSEA_ENABLE_GMRT, OSEA_ENABLE_UK_JNCC, OSEA_ENABLE_JP_GTTM, OSEA_ENABLE_EU_TRILAWATT or OSEA_ENABLE_GEBCO_FALLBACK to OFF in the generation
environment to omit it. Unreviewed products have no switch. A changed
checksum fails acquisition. Review metadata and rights, update the inventory
and run python3 tools/depth-rules.py before accepting a new edition.
The build and consumer must pin the same public reader. Cache keys include
the clipped footprint, source policy, processing code and GDAL release.
Only trust caches from the corresponding protected workflow.

Publication first looks for reviewed inputs in a private container package,
bbn-depth-sources, so one unreachable server cannot stop a release.
[tools/depth-cache.py](../tools/depth-cache.py) stores each input under its
pinned digest and checks it after download. The generator then checks it
again. A missing or unusable copy falls back to the original source. Run
the Seed private depth cache workflow after adding a source. It uploads
only what is missing. The three largest NIED grids stay in their own package.

See [European depth supplements](europe-bathymetry.md) for sources and validation limits.

### Source-aware depth bands

Overview and General use bounded coarse lattices. Coastal uses up to 240
samples/degree. The shared physical Approach/Harbor tile selects a reviewed
per-source density (for example 1800 for NIED, 3000 for Perth, 6000 for the
Baltic 10 m model). Coarser inputs retain coarser grids. Source-local density
does not apply at broad scales; the clipping envelope plus a two-pixel halo
bounds memory. Densities are rounded up to a multiple of four, so neighboring
tiles share one sampling lattice and contours meet at their seams. Source resolution is not
survey accuracy. Harbor and Approach share the same physical attachment; BBN
uses its existing portrayal and scale filtering, without any new provider.

Enable broad and fine bands where the reviewed input supports them. Zooming in
only adds contours: every level a source draws on one band is also listed for
each finer band the source supplies. A level missing from the finer list erases
that line where the finer chart takes over. `tests/depth-policy.py` checks this
for the whole registry. Contours and areas carry the upper display limit of
their band as SCAMIN, so 1:200,000 on Approach.
The shallowest area of a tile starts at the deepest listed level that lies
above every sample. Water shoaler than the first level stays unknown.

Retain GEBCO for Overview, General and Coastal context at 50 m and deeper, not
Approach/Harbor. A finer source that owns only part of an Approach/Harbor cell
therefore leaves the rest of that cell without GEBCO contours.
NIED's mixed-source native lattice extends to fine charts only with 20 m
and coarser levels; its datum and GEBCO-infill limitation remain explicit.
The Australian 250 m model provides only coarse context on the fine
physical band. Regional European and local models use source-specific
levels and mask NoData; exact ownership overlaps are never blended across
vertical references. BSH's Baltic 10 m raster has a distinct unverified
native datum and is not assumed to match the 50 m NHN models.

An expanded model release must verify every candidate attachment and preserve
the previously covered depth cells. The European same-geography comparison
recreates the new catalog from the independently built survey-only snapshot;
old catalog headers are not authorized by the new registry.
