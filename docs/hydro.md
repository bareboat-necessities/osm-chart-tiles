# OSEA 6 hydrographic experiments

Evaluation only. The public base still treats water as unsurveyed. No hydrographic rights are implied by successful downloads. The source importer and benchmark have no publication step.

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

GDAL applied corrections across 81 base cells. Source-order delta streams required 5,545,735 bytes. Morton ordering required 4,887,387 bytes for 861,148 charted soundings (5.68 bytes each including block metadata). Geometry and coverage required 96,632,666 bytes including 65,233 depth areas and 65,124 contours. Every block was decoded and compared against the normalized input. These are private engineering blocks. They exclude catalog costs and geographic retile overhead. FNC NL differs by 31 soundings and uses a different source snapshot. Total product compression cannot be inferred from these measurements.

Each checksummed Zstandard frame contains OH, byte 6, length-prefixed CBOR source metadata, point count and three signed delta streams (E7 longitude, E7 latitude, depth in source increments). Integers use unsigned little-endian base 128 with ZigZag for negative deltas. Shapes carry CBOR attributes, packed path count and polygon bit, then counted vertex lists. Zero defines a new directed segment by endpoint delta. Other codes select one-based segment index and reversal bit. Segment references are local to a block. No triangles are stored.

The original DSID, sounding datum code, depth multiplier, group attributes and survey metadata layers remain separate. Product dates are not survey dates. Survey linkage, coverage clipping, cross-cell deduplication and automated release clearance remain outstanding.

## Source restrictions

Rijkswaterstaat publishes [ENC information](https://www.rijkswaterstaat.nl/zakelijk/zakendoen-met-rijkswaterstaat/werkwijzen/werkwijze-in-gww/data-eisen-rijkswaterstaatcontracten/elektronische-vaarwegkaarten). Redistribution, derivative rights and mandatory attribution for these specific exchange sets remain unverified. Do not redistribute the inputs or derived blocks.

FNC reports restrictions on BSH access and navigational use. German BSH bathymetry, SKN, marks, tidal streams and FNC derivatives are excluded pending dataset-specific review. EMODnet DTM is a modeled surface and cannot supply surveyed soundings. No terrain fallback is used.

## Private geographic candidate

Run `build/generator/osea-hydro-tiles /tmp/private-blocks base/catalog.json private` against a freshly generated v6 base. Use a new destination. The tool clips features to quarter-degree cells and assigns points with half-open bounds. Each physical detail row can reference an independent SHA-256 and byte size under `depth`. Both views share the same immutable `<sha256>.depth.pack`. Each payload is a series of varint lengths followed by individually checksummed blocks. The local evaluation marker prevents release. Do not copy the private files to a public service.

[Candidate measurements](fnc-candidate.json) use 72 available working cells selected within one grid step in each direction of the benchmark windows. They were rebuilt through the native bands command using the pinned Natural Earth and OSMSHP inputs. The 259 physical geographic slices expose 329 logical charts. The debug generator took 165.04 s, including verification. There were 50,229,414 geographic pack bytes, 84,958,097 depth pack bytes in 24 detail cells and a 289,317-byte catalog. The BBN model verifier decoded all 329 charts. The catalog is explicitly incomplete. Broad sheets only receive thematic input from these selected cells, so the smaller geographic byte counts cannot be used to claim savings relative to a full product. Within the test area only Rijkswaterstaat data were loaded. German waters without such input retain the unknown-depth surface.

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
