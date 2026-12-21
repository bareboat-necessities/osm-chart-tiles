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
| Compressed OH6 bytes | 9,834,964 | 2,728,404 |
| Baseline download bytes | 80,323,166 | 84,647,773 |
| Supplemented download bytes | 90,221,216 | 87,400,956 |
| Physical tiles with depth | 418 | 129 |
| Tiles with multiple sources | 3 | 13 |
| Contour geometries | 41,132 | 9,021 |
| Area geometries | 31,779 | 7,521 |
| Point observations | 0 | 0 |
| Supplement generation seconds | 47.21 | 16.35 |
| Peak child process RSS KiB | 531,180 | 187,444 |
| BBN logical views decoded | 3,582 | 1,633 |
| BBN baseline verification seconds | 5.22 | 7.07 |
| BBN supplemented verification seconds | 6.83 | 7.85 |
| BBN baseline verification peak RSS KiB | 34,776 | 41,720 |
| BBN supplemented verification peak RSS KiB | 34,980 | 42,124 |

Times are single runs on a shared x86-64 executor with local inputs.
They include source validation and exclude network acquisition.
Australia was timed before adding the derived block cache and finalizing
the processing fingerprint. Japan used an empty block cache. Repeating
Japan with 150 cached blocks took 6.62 seconds and reproduced the catalog
byte for byte. The BBN timings cover package validation, extraction,
feature conversion and hashing in osea-product-check. They do not measure
mesh preparation or SQLite writes.

Australian source tile incidences were national 353, Perth 56 and GEBCO 12.
Japanese incidences were eastern Japan 31, Nankai 28, Japan Sea 14 and
GEBCO 69. A tile may contribute to several counts. The figures cannot
establish a water area percentage or effective survey resolution. Areas
and contours share edge records and compression. Their independent
compressed byte contributions have not been measured.

## Release checks still required

Rebuild the final Australian candidate, check the live CI outputs, inspect
coastlines, source boundaries, color and labeling in rendered day and night
views, and benchmark cold and warm BBN preparation on each target. The
measurements above are local candidates only. Do not interpret these
grids as a navigational survey.
