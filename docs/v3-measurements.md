# OSEA 3 reader and publisher measurements

## Inputs and equivalence

Debian 13 amd64, GCC 14 Release. The comparison reader and producer came from fcd6cbe607b39947f6caae3f03a65e5e50b588dc. Both used the same frozen two-cell working set and supplementary geography from tests/bands.sh. The source catalog hash was e8281af65232a1c92fb10ce5f131bee32d9ab2c36b2b04b5a3d88d04fee7745b. Both produced 311 charts over all six bands, with 467 decoded rows. The SHA-256 of the ordered output from `osea-inspect catalog.json --verify --dump` was f4fd444e12a320b33b15288afafafefedbd272dd800cbe66696b463da78542ad after each build.

A second test froze 21 real slices from public catalog 150563e024119bd52b6fafba3dba2894c2094522fe871fb3b9af22587a172a5f. See [the slice hashes](v3-inputs.sha256). These cover Amsterdam, Helsinki, Mallorca and Gibraltar with three bands available for Amsterdam and six at the other sites. A measurement harness passed each directory entry's working-layout block through publicFrame and the generator's checksummed compressor, updating frame offsets and lengths. The public reader has no old-format decoder. For the 21 tiles in filename order, the two standalone readers gave the same SHA-256 of concatenated `--dump` output, 243375cbbab7a0ad747434e90aa88334b2ce8065957cc56bfa61bb03031bfd3c. This covers exact geometry and edges, links, attributes, raw names and tags, revision metadata, owner anchors, reconstructed SCAMIN and reasons.

## Size by band

| Band | Tiles | Frames | Prior bytes | New bytes | Prior raw | New raw |
|---|---:|---:|---:|---:|---:|---:|
| 1 | 4 | 10 | 212,018 | 197,774 | 581,409 | 581,284 |
| 2 | 4 | 14 | 106,972 | 104,803 | 225,888 | 222,873 |
| 3 | 4 | 167 | 1,144,696 | 1,140,790 | 2,748,156 | 2,700,740 |
| 4 | 3 | 51 | 512,188 | 516,814 | 1,295,663 | 1,209,399 |
| 5 | 3 | 423 | 2,782,446 | 2,726,291 | 8,506,402 | 6,521,341 |
| 6 | 3 | 578 | 3,591,312 | 3,508,612 | 11,154,175 | 8,419,063 |
| Total | 21 | 1,243 | 8,349,632 | 8,195,084 | 24,511,693 | 19,654,700 |

Tile bytes include headers and directories. Packs are simple concatenations. Band 4 grew by 4,626 bytes. Total compressed size fell 1.85% with level 12, while uncompressed frame bytes fell 19.81%. A preliminary level 6 trial, even without checksums, grew to 8,368,537 bytes. The final compressor preserves the source generator's checksums and window limit. Compression level accounts for part of the reduction. For the same selected working blocks, three single-threaded runs of conversion, semantic checking and compression took 2.969, 2.520 and 2.431 seconds, excluding pack transfer. The preliminary level 6 runs took 1.830, 1.261 and 1.455 seconds. The 180-minute publication budget remains to be tested on the actual European working set.

Summing canonical CBOR encodings of individual fields gives the following comparisons. Container framing outside fields is excluded. Neither side attributes compressed bytes to individual fields.

| Field | Prior | New |
|---|---:|---:|
| Paths and edges | 10,798,328 | 10,798,328 |
| Visibility reason | 4,739,839 | 317,453 |
| String pool, including literal reasons | 1,094,912 | 2,079,668 |
| Attributes | 2,747,536 | 1,250,190 |
| Source pairs | 722,266 | 710,292 |
| Classes | 74,274 | 186,084 |
| Associations | 133,604 | 109,816 |
| Revision | 2,107,338 | 2,107,338 |
| ID, anchor and ownership | 2,024,394 | 2,024,394 |

Of 63,097 thematic rows, 32,310 were Building and 15,269 were Road. Scale appeared on all 63,097. The input contained 1,041 distinct source keys. Common keys have fixed IDs and the long tail uses frame-local spellings. Stable class codes cost more bytes than small local string offsets.

The 311-chart fixture rebuilt deterministically five times per version with byte-identical catalogs within each version. End-to-end local generation and checking took 177.1, 135.4, 149.3, 141.0 and 141.1 ms for v2, then 360.6, 175.9, 205.5, 148.3 and 171.6 ms for v3 in alternating order. The median rose from 141.1 to 175.9 ms. This small fixture has far fewer rows per chart than the site samples.

## Reader

Build [reader-bench.cpp](../tools/reader-bench.cpp) against each reader with `c++ -std=c++20 -O3 -Iinclude tools/reader-bench.cpp build/libosea.a -lzstd -lcrypto -o reader-bench`. Use the identical probe source at both revisions. Pass the sorted tile filenames and alternate process order for six pairs. The full pass selects every frame. The partial pass selects the southwest quarter, skips surfaces and applies the band's compilation denominator. Times include file I/O and a no-op visitor. C++ allocation counts and peak live requested bytes exclude parsing the catalog, Zstandard's C heap and process overhead.

| Read | Frames | Rows | C++ allocations | Peak bytes | Median ms | Trials in ms |
|---|---:|---:|---:|---:|---:|---|
| v2 full | 1,243 | 63,139 | 6,747,860 | 4,980,851 | 815.14 | 776.1, 926.6, 703.7, 747.2, 1261.2, 854.1 |
| v3 full | 1,243 | 63,139 | 1,824,755 | 2,749,034 | 320.73 | 396.2, 316.0, 302.6, 322.1, 324.8, 319.3 |
| v2 partial | 410 | 8,728 | 2,400,355 | 600,175 | 279.25 | 264.3, 252.3, 368.2, 237.7, 313.9, 294.2 |
| v3 partial | 410 | 8,728 | 639,872 | 300,900 | 100.85 | 101.5, 114.6, 94.2, 109.2, 99.8, 100.2 |

Shared host scheduling and warm OS cache affect these runs. The two fixtures do not certify European release coverage or physical Raspberry Pi performance. The live product should move only after verification of the complete candidate and BBN output on the same snapshot.
