# Pacific depth evaluation on Debian Trixie amd64

On 21 December 2026 we downloaded the two live v6 catalogs and every
referenced geography pack. The regional supplement runs reused those
geographic inputs, with no PBF rebuild. Before and after comparisons
verified equality of the asset tables and of each geographic tile row
after removing the depth reference.

| Measurement | Australia | Japan |
| --- | ---: | ---: |
| Geographic assets, unchanged bytes | 79,292,667 | 84,166,232 |
| Baseline catalog bytes | 1,030,499 | 481,541 |
| Supplemented catalog bytes | 1,093,585 | 506,320 |
| Compressed depth block bytes | 9,835,026 | 2,730,896 |
| Baseline download bytes | 80,323,166 | 84,647,773 |
| Supplemented download bytes | 90,221,278 | 87,403,448 |
| Physical tiles with depth | 418 | 129 |
| Tiles with multiple sources | 3 | 13 |
| Contour geometries | 41,132 | 9,021 |
| Area geometries | 31,780 | 7,669 |
| Point observations | 0 | 0 |
| Supplement generation seconds | 48.05 | 16.35 |
| Peak child process RSS KiB | 540,380 | 187,444 |
| BBN logical views decoded | 3,582 | 1,633 |
| BBN baseline verification seconds | 5.22 | 7.07 |
| BBN supplemented verification seconds | 8.40 | 7.95 |
| BBN baseline verification peak RSS KiB | 34,776 | 41,720 |
| BBN supplemented verification peak RSS KiB | 34,852 | 42,000 |

Times are single runs on a shared x86-64 executor with local inputs.
They include source validation and exclude network acquisition.
Generation timings precede the final E7 validity pass. Both regions started with empty derived block caches. Repeating with
469 cached blocks for Australia took 6.66 seconds and 150 cached blocks
for Japan took 6.62 seconds. Each reproduced its catalog byte for byte.
The final topology pass was replayed on the independently hashed
intermediate depth blocks. All sizes, feature counts and BBN checks above
refer to the corrected outputs. Rebuilding the polygons after quantization
and checking OGR validity found 158 invalid rings in Japan and two in
Australia before repair. After repair all 39,449 polygons passed.
The BBN timings cover package validation, extraction,
feature conversion and hashing in osea-product-check. They do not measure
mesh preparation or SQLite writes.

Australian source tile incidences were national 353, Perth 56 and GEBCO 12.
Japanese incidences were eastern Japan 31, Nankai 28, Japan Sea 14 and
GEBCO 69. A tile may contribute to several counts. The figures cannot
establish a water area percentage or effective survey resolution.

### Compression accounting

| Metric | Australia | Japan |
| --- | ---: | ---: |
| Metadata and framing bytes | 314,415 | 104,170 |
| Area marginal bytes | 8,909,585 | 2,481,122 |
| Contour marginal bytes | 611,026 | 145,604 |
| Uncompressed depth frame payload bytes | 18,689,088 | 5,500,402 |
| Traversed segments | 4,647,895 | 1,417,421 |
| Unique undirected segments within blocks | 1,712,189 | 529,333 |

For each block, re-encode the header alone, then the header plus areas,
then the complete block. Charge framing to metadata and successive byte
differences to the two geometry types. The attribution depends on encoding
order because the layers share edges and compression. Unique edge counts
measure reuse and do not directly measure saved bytes.

## Release checks still required

Check the live CI outputs, inspect
coastlines, source boundaries, color and labeling in rendered day and night
views, and benchmark cold and warm BBN preparation on each target. The
measurements above are local candidates only. Do not interpret these
grids as a navigational survey.

## Water coverage audit

Each row uses that band's decoded UnsurveyedArea polygons as its denominator,
including holes and the water in the offshore margin. Dissolve DEPARE by
source in each tile, intersect with that surface, and sum spherical areas
using a radius of 6,371.0088 km. Only the intersection counts as covered.
The bands overlap geographically and must be reported separately.

| Band | Australia covered | Australia remaining | Japan covered | Japan remaining |
| --- | ---: | ---: | ---: | ---: |
| Overview | 14.68% | 85.32% | 34.83% | 65.17% |
| General | 70.58% | 29.42% | 36.88% | 63.12% |
| Coastal | 78.67% | 21.33% | 90.72% | 9.28% |
| Approach | 2.75% | 97.25% | 0% | 100% |
| Harbor | 2.75% | 97.25% | 0% | 100% |

Remaining water includes depths shallower than the first published interval.
These are area-fill statistics. They cannot establish the resolution or
reliability of a survey. At Coastal scale about 1,040 km² of the Japanese
polygons and 19 km² in Australia extend outside the simplified water
surface. The BBN importer applies the corresponding local water mask to
modeled geometries. No OSM coastline is copied into the independent packs.

The public inspector's `--verify` mode checks the byte length and hash of
every modeled supplement staged beside the catalog. It decodes the blocks,
checks geometry bounds and layer types, rejects sampled soundings and
compares the ordered source identifiers and complete attribution records
with the catalog. Run the registry publication check separately to establish
that those catalog entries correspond to approved editions.
