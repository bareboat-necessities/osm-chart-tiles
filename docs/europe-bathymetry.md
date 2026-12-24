# European depth supplements

Use the same OH6 attachment builder, content-addressed cache, reader and release gate as the Pacific regions. Start with a fresh geography catalog and run the existing HE622 step first. From the repository root with GDAL Python bindings and the generator built, run

```sh
python3 tools/bathymetry.py europe catalog.json --exe build/generator/osea-bathymetry --cache cache
python3 tools/check-depth.py europe catalog.json --files
python3 tools/emodnet-inventory.py hr-review.json
```

The registry in config/bathymetry.json records bounds, source versions, digests and attribution. See [notices](../OSEA-NOTICES.md). Existing HE622 supplements take precedence. Each physical cell is processed separately. Finer bands add levels of detail and keep every contour of the broader ones. No vertical transformations or invented surveyed soundings are applied.

| Source | Scope and limitations |
| --- | --- |
| BSH North Sea and Baltic 50 m | Coastal contours at 5, 10, 20, 30, 50, 100, 200 and 500 m where the model reaches them. Shared Approach and Harbor geometry starts at 2 m. BSH heights are negated in DHHN2016 without tide correction. The North Sea sentinel is -99999. Baltic zero padding is conservatively excluded. Only sampled pixels take precedence over EMODnet. HE622 attachments and the Fehmarn strip retain priority. Disable both grids with `OSEA_ENABLE_DE_BSH=OFF`. |
| BAW Trave | 1 m XYZ model decimated to original samples on a 5 m lattice, DHHN92 (EPSG:5783). Valid pixels first, no invented measurements, preserve unknown survey currency. Coastal and shared Approach/Harbor. |
| GEBCO | Overview, General and Coastal context at 50, 100, 200, 500, 1000, 2000 and 4000 m (Overview starts at 200 m and omits 500 m). Never on Approach or Harbor. |
| Kartverket | Eleven selected 50 m grid windows in Norway, including the Bodø approaches and the Harstad gap between Lofoten and Tromsø. Exclude voids and land. Treat vertical reference as unverified. |
| Syke | Inland isolines in the Saimaa window only where detail cells survive the standard geography filter. This does not add coastal coverage. |
| EMODnet 2024 | Approved for explicitly non-navigational contextual visualization only, including selected Baltic and Mediterranean shared Approach/Harbor cells. The [2024 product metadata](https://erddap.emodnet.eu/erddap/info/bathymetry_dtm_2024/index.html) permits free redistribution but warns against navigation and safety at sea. 116 m nominal spacing is not survey resolution. No soundings; retain partial-survey pattern, attribution and warning. |
| SOCIB | [High-resolution coastal topobathymetries v1.0.0](https://doi.org/10.5281/zenodo.20379067), CC BY 4.0; Cala Millor, Muro and Son Bou reviewed survey slices, 10 m interpolated grid. Only QC 1/2/8, no data outside the footprint, geoid reference retained. |
| Fehmarn Belt | [Mohrmann & Kampmeier (2021)](https://doi.org/10.1594/PANGAEA.938628), CC BY 4.0, small reprojected research survey strip, unknown vertical datum. Context only, not a harbor survey. |
| EMODnet HR | Three individually reviewed EMODnet-created composite grids are enabled: Kiel approach, Venice Lagoon and Corinth Gulf. Their exact numeric NetCDF elevation members, LAT reference, source records and archive/member digests are pinned. The unreviewed inventory remains excluded; no blanket permission or quality inference follows from the EMODnet catalogue. Use --snapshot with saved WFS GeoJSON to reproduce an inventory. |
| BSBD | Excluded due to electronic display restrictions. |
| Traficom | Excluded. The official limited hydrographic-data license requires a publication permit and bars commercial and navigational use; a warning does not grant broader redistribution rights. |
| Danish DDM50 v2 | Rights are suitable for OSEA's attributed non-navigation derivative. Official metadata records 50 m, EPSG:3034 and DKMSL(2022), but the current Download API requires a private account key and returns temporary job URLs. Excluded until a reproducible official file and digest can be acquired by publication CI. |
| Spanish MBAR24 | Excluded because the official CC BY-NC 4.0 license and registration/purpose acceptance would impose a noncommercial restriction on downstream OSEA use. |
| ICGC Catalonia | Eligible CC BY 4.0 1 m topobathymetry in ETRS89 with EGM08D595 orthometric heights. The official COG endpoint returned 503 during review, so no unverified substitute or invented digest was admitted. |
| German Baltic DTM 10 m | [Official source metadata](https://gdi.bsh.de/de/metadata/Digital-Terain-Model-of-the-Baltic-Sea-10-m.xml) grants CC BY 4.0 but prohibits navigational use. Context only, Coastal and shared Approach/Harbor, unknown native vertical reference retained. Sampled on 6000 samples/degree in detail, roughly 11–19 m at Baltic latitudes. Only valid pixels displace the 50 m or EMODnet layers. |
| Gulf of Lions (2003) | CC BY 3.0 shapefiles have no coordinate reference system declaration or verified vertical datum. Excluded. |
| Other national and regional models | Disabled pending source, rights and quality checks. |

## License and display boundary

The published OSEA derivatives are contextual visualization, not official nautical charts or safety inputs. The operator requested retaining the explicit warning and incomplete survey portrayal. The EMODnet full DTM permits redistribution; this is not permission to navigate using it. BSBD explicitly forbids electronic chart display and remains excluded regardless of warnings. The higher-resolution EMODnet inventory remains excluded until each individual product is reviewed. Do not infer survey reliability or navigable clearance from a colored area.

## Validation limits

An isolated test used the planned European grid with placeholder geography references and real depth inputs. Of 328 distinct HR download URLs, 295 intersected the retained footprint across 843 cells. This measures potential coverage only. The Saimaa window yielded a single retained contour. Inspect coastlines, seams and inland alignment against the completed geography before enabling publication. Do not interpret these checks as evidence of safe depths, complete coverage or chartplotter performance.

## Previous depth-only benchmark (before contextual EMODnet admission)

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

## Expanded contextual detail validation

On the released survey-only European geography (before the Oslofjord regeneration), the three SOCIB sites and Fehmarn test generated 121 contours and 115 depth areas in five physical detail cells. A subsequent read-only development build attached the selected 2024 EMODnet DTM in addition to the four local surveys: 717 new physical owners, of which 648 are shared Approach/Harbor owners and 69 Coastal owners, 93,000 contours and 59,572 depth areas. The existing three HE622 owners were retained. The resulting 720 unique depth packs total 17,895,258 bytes including HE622. The public catalog source/footprint verifier succeeded; the 810,590,182-byte geography was unchanged. This isolated test excludes GEBCO, Kartverket and Syke additions and is not the final public catalog or a nautical accuracy certification.

The 10 m SOCIB grids preserve the reviewed 2024 time coordinate and allow only the declared QC codes (1, 2 or 8). All observed populated cells in the reviewed slices are interpolated (flag 8); no sampled pixel is converted into a surveyed sounding. The grid processor allocates only the bounded footprint plus halo when using the finer shared lattice for local research grids.

## TrilaWatt Wadden Sea

The [2025 publication record](https://doi.org/10.48437/366eab-3640c8) identifies Milbradt and Pineda's annual interpolated 10 m models (CC BY 4.0, ETRS89 UTM32, DHHN2016). The three separately downloaded region archives (Germany and Netherlands 2021, Denmark 2020) were inspected at native resolution. Their rasters have non-finite fields outside the source footprint, not zero-filled extensions. Whole-archive and selected TIFF digests are pinned in the source registry. Prefer the independent local RWS and survey products where available; use TrilaWatt before the broad 50 m fallback. Original vertical reference is not chart datum. The 2022 prototype and the older EasyGSH data are not necessary for this coverage increment: TrilaWatt is the newer directly licensed compilation from the same BAW product family and covers the selected Wadden Sea increment without duplicating EasyGSH geometry. Enable/disable with `OSEA_ENABLE_EU_TRILAWATT`.
