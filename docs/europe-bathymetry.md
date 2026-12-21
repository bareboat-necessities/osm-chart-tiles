# European depth supplements

Use the same OH6 attachment builder, content-addressed cache, reader and release gate as the Pacific regions. Start with a fresh geography catalog and run the existing HE622 step first. From the repository root with GDAL Python bindings and the generator built, run

```sh
python3 tools/bathymetry.py europe catalog.json --exe build/generator/osea-bathymetry --cache cache
python3 tools/check-depth.py europe catalog.json --files
python3 tools/emodnet-inventory.py hr-review.json
```

The registry in config/bathymetry.json records bounds, source versions, digests and attribution. See [notices](../OSEA-NOTICES.md). Existing HE622 supplements take precedence. Each physical cell is processed separately. Different bands retain distinct levels of detail. No vertical transformations or invented surveyed soundings are applied.

| Source | Scope and limitations |
| --- | --- |
| GEBCO | Regional overview and general context only. |
| Kartverket | Nine selected 50 m grid windows in Norway. Exclude voids and land. Treat vertical reference as unverified. |
| Syke | Inland isolines in the Saimaa window only where detail cells survive the standard geography filter. This does not add coastal coverage. |
| EMODnet 2024 | Use --local-evaluation on a separate fresh catalog for the Baltic and Mediterranean subsets. Interpolated LAT elevations remain excluded from releases pending product review. |
| EMODnet HR | Inventory only. Intersect footprints with retained cells, group by download URL and review individual metadata, rights, datum and achievable resolution before enabling. Use --snapshot with saved WFS GeoJSON to reproduce an inventory. |
| BSBD | Excluded due to electronic display restrictions. |
| Traficom, Danish DDM50, Spanish MBAR24 | Excluded pending clearance of product-specific usage restrictions. |
| ICGC Catalonia | Candidate vector input. Downloads returned HTTP 503 during evaluation. No unverified digest is accepted. |
| Other national and regional models | Disabled pending source, rights and quality checks. |

## Validation limits

An isolated test used the planned European grid with placeholder geography references and real depth inputs. Of 328 distinct HR download URLs, 295 intersected the retained footprint across 843 cells. This measures potential coverage only. The Saimaa window yielded a single retained contour. Inspect coastlines, seams and inland alignment against the completed geography before enabling publication. Do not interpret these checks as evidence of safe depths, complete coverage or chartplotter performance.

## Depth-only benchmark

The grid test used real elevation inputs, warm input downloads, an empty processed block cache and the planned 10,244 physical owners. All three HE622 cells were preserved. The first standard run took 80.5 seconds. Reusing 471 cached blocks took 21.2 seconds and reproduced the catalog byte for byte. Timings are for a Linux amd64 development build with separate standard and evaluation catalogs sharing a cache. The POSIX generator locks shared cache and output directories to prevent simultaneous writes. BBN's isolated depth importer decoded all the following features, including HE622. The importer test rejected any invocation of point sounding normalization.

| Inputs | Physical supplements | Pack bytes | Contours | Depth areas |
| --- | ---: | ---: | ---: | ---: |
| Standard | 370 | 13,728,768 | 89,180 | 65,672 |
| Including local EMODnet | 439 | 15,632,706 | 102,064 | 73,035 |

These totals exclude geography, catalog, storage overhead, preparation and rendering. GDAL reported invalid intermediate rings around several islands. The repaired blocks passed the Pacific topology validator. Visual verification is still required.

## German Baltic comparison

The [FNC download page](https://freenauticalchart.net/download/) offered DE and NL SENC archives. The DE ZIP (SHA-256 99afd032815201f25cf5df35689cb89d781d5623f85cf0cb49d062e36c486394) contained 323 charts. Run tools/fnc-benchmark.py with that archive and the target catalog. Each row counts whole charts overlapping a quarter-degree window after exclusions.

| Window | Compressed FNC bytes | FNC areas | FNC contours | FNC soundings |
| --- | ---: | ---: | ---: | ---: |
| Kiel | 6,787,741 | 691 | 1,019 | 3,698 |
| Rostock | 5,181,664 | 799 | 954 | 3,123 |
| Rügen | 4,341,022 | 383 | 488 | 2,181 |

All three windows intersect the same 8,447-byte OSEA overview supplement. OSEA adds no surveyed soundings there. FNC has much richer detail. These byte counts cannot be compared as equivalent content. Bergen and Venice had no intersecting charts from this archive. No equivalent Scandinavian or Mediterranean FNC archive was identified.
