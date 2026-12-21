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
