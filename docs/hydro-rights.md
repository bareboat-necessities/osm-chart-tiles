# Source review and publication decisions

Reviewed 2026-12-21. The OSEA community chart is for evaluation and is unsafe for navigation. A public download, a licence for transformation and permission for navigation are separate questions. Neither a recent file timestamp nor a weekly correction proves a recent survey.

## Netherlands

The [Rijkswaterstaat open-data policy](https://www.rijkswaterstaat.nl/zakelijk/open-data) supports reuse in general. The [ENC page](https://www.vaarweginformatie.nl/frp/main/infra/enc) and its [Dutch text](https://www.vaarweginformatie.nl/frp/api/webcontent/pagecontent/frp.enc/nl/DESKTOP) describe usage 7 IENC at 1:2,000, weekly updates when depths change in Zeeland and the Waddenzee, and integrated partner contributions. The Port of Rotterdam and some municipal products have separate producers.

[Commission Implementing Regulation (EU) 2023/138](https://eur-lex.europa.eu/legal-content/EN/TXT/?uri=CELEX%3A32023R0138), Annex 6.1 and 6.3, covers Inland ENC and navigation-channel depth contours. Covered inland waterway datasets must be available for reuse under CC BY 4.0 or equivalent or less restrictive open terms. [Directive (EU) 2019/1024](https://eur-lex.europa.eu/eli/dir/2019/1024/oj/eng), Article 1(2)(c), excludes documents for which third parties hold intellectual property rights. Check geographic scope, rights holders and the actual licence for the requested layers.

The [download inventory](https://www.vaarweginformatie.nl/frp/api/webcontent/downloads?pageId=infra/enc) identifies RWS as author. The downloaded README files for IDs 4857759746 and 4859770947 contained two bytes and zero bytes respectively. Neither supplied layer rights. The portal disclaimer covers data quality. I found no explicit licence for all SOUNDG, DEPARE and DEPCNT objects, including partner data outside the navigation channel. [Defence Hydrographic Service charts](https://www.defensie.nl/onderwerpen/h/hydrografie/distributie-zeekaarten-en-publicaties/aanvragen-hydrografische-data) have a separate licensing route. Their terms do not settle RWS inland chart rights.

**Decision** — keep these two RWS exchange sets and derivatives local. Do not infer that reuse is prohibited. Obtain dataset-specific metadata or confirmation from RWS covering modified, clipped and compressed redistribution on GitHub, commercial and non-commercial downstream use, attribution, partner exclusions, applicable navigation restrictions and correction obligations. Record the response against the editions and checksums in [the acquisition log](hydro.md). The public writer rejects RWS references even if the local marker is removed.

## Germany

| Source | Evidence | Treatment |
| --- | --- | --- |
| [BSH nautical hydrographic WMS](https://gdi.bsh.de/mapservice/Hydrographic-Data-for-Nautical-Products-WMS?service=WMS&request=GetCapabilities) | AccessConstraints, updateSequence 29213, lists GeoNutzV, credit Quelle © BSH 2007, and an explicit prohibition on navigational use. [§2](https://www.gesetze-im-internet.de/geonutzv/__2.html) and [§3](https://www.gesetze-im-internet.de/geonutzv/__3.html) cover reuse, credit and changes. | No operational chart distribution. Obtain clarification on the specific vector layers before use in navigation. |
| [FNC source archive](https://github.com/quantenschaum/mapping/tree/671c58ddd953570f46050c6e5388fdae11871e63) | Initial acquisition 2026-04-27. SOUNDG from 2026-03-02. DEPARE and DEPCNT updated 2026-12-19. [FNC notes](https://freenauticalchart.net/download/) describe loss of source access. | Offline compression experiment only. No verified common sounding datum, current corrections or survey date. The benchmark emits aggregate counts only. |
| [BSH INSPIRE seabed grids](https://gdi.bsh.de/en/feed/Elevation-Bathymetry.xml) | Separate open feed updated 2026-08-28. [dl-de/by-2-0](https://www.govdata.de/dl-de/by-2-0) permits modification and redistribution with source, licence, dataset link and change notice. Required credit is “Quelle: Bundesamt für Seeschifffahrt und Hydrographie”. | Approved for modeled contours and areas only. The [North Sea](https://www.govdata.de/suche/daten/digitales-gelandemodell-der-nordsee-50-m) and [Baltic](https://data.gov.de/suche/daten/digitales-gelandemodell-der-ostsee-50-m) product records identify ETRS89 / UTM 32N and DHHN2016 heights (EPSG:7837, metres). Preserve this datum. No surveyed soundings. |
| [BSH Baltic DTM 10 m](https://gdi.bsh.de/de/metadata/Digital-Terain-Model-of-the-Baltic-Sea-10-m.xml) | Official metadata updated 2026-08-26, CC BY 4.0, source credit BSH, expressly prohibits navigation. Verified 2025-12-17 TIFF (549,922,838 bytes, SHA-256 `2ada8caee521594f37f4e4178234f177329cc5534954132f3142c03a449347ff`), EPSG:25832, negative values -48.490 to -0.013 m, Float32 NoData -FLT_MAX. Vertical reference is not stated. | Approve contextual modeled depth visualization only. Preserve unknown native vertical reference, independent masks and 5 m or coarser contour levels; no soundings. |
| [BAW EasyGSH-DB](https://coast.baw.de/easygsh/EasyEN_DownloadG.html) | [CC BY 4.0, Bundesanstalt für Wasserbau](https://nokis.mdi-de-dienste.org/trefferanzeige?docuuid=d71ca8f4-4226-40ac-99e5-2e45388f92e5). German Bight, modeled annual bathymetries and isolines through 2016. | Historical morphology only. Especially sensitive to sediment changes near the Elbe and Wadden Sea. |
| [BAW Trave DGM](https://doi.org/10.48437/0bda38-efde51) | [CC BY 4.0 metadata](https://api.datacite.org/dois/10.48437/0bda38-efde51). Interpolated 1991–2023 echo surveys around Lübeck, Travemünde and Lübeck Bay. | Reviewed archive DGM_Trave_BAW_2023.zip SHA-256 `fca770bb5c06a739c912268c5acbb1ecef5a7b9ab628976f7d0da4aa7d7eb169`. Included PDF specifies EPSG:25832, 1 m center-registered XYZ, NHN DHHN92 (EPSG:5783). Approved for contextual modeled depth, not soundings; only originals on the selected 5 m lattice; no padding/interpolation. |
| [HE622, PANGAEA.972152](https://doi.org/10.1594/PANGAEA.972152) | Keller, Mohrmann, Stauffer and Baban, 2025. [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). June 2023 Tiefe Rinne survey. | Accepted for historical MSL contours in one Helgoland cell. Source, transformation, credit and restrictions travel in both the catalog and layer. |
| [HE622, PANGAEA.972153](https://doi.org/10.1594/PANGAEA.972153) | Keller, Mohrmann, Stauffer and Baban, 2025. [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). June 2023 Sylt multibeam grid. | Historical MSL contours in two cells west of Sylt. Preserve credit, licence, change notice and use restrictions. |
| [Sylt PANGAEA.898407](https://doi.org/10.1594/PANGAEA.898407) | Cysewski and coauthors, 2019. CC BY 4.0. September 2016 survey, Normal Null on EGG97. | Opt-in local point experiment. Independent of HE622. |

The [downloaded BSH grid archive](https://gdi.bsh.de/de/data/Elevation-Bathymetry.zip) measured 77,079,181 bytes, SHA-256 `c3d95ffcb30d100e0ea74f50bf2f58b7336a17dd5f0790b6f6156011ff79544b`. The two 50 m grids measured 8,000 × 4,000 pixels (Baltic) and 7,500 × 6,194 pixels (North Sea). These are grid extents including masked cells.

### Reproduce the non-navigation BSH archive test

Use a local directory with the three Git LFS payloads from the linked snapshot. The benchmark verifies the file digests and revision-specific layout. It groups by chart, separates the two vintages, retains point identifiers and exceptional source coordinates, and measures checksummed blocks after decoding them again. The four whole source charts are not the quarter-degree FNC windows.

```sh
cmake --build build --target osea-bsh-benchmark
build/generator/osea-bsh-benchmark /path/to/local/archive
```

| Cell | Soundings | Point bytes | Areas | Contours | Shared geometry and attributes, bytes |
| --- | ---: | ---: | ---: | ---: | ---: |
| Cuxhaven DE5NOCUX | 340 | 3,546 | 72 | 100 | 20,525 |
| Helgoland DE5NOHGL | 1,599 | 12,987 | 219 | 434 | 138,946 |
| Kiel DE5OSKIL | 1,068 | 9,316 | 132 | 292 | 88,233 |
| Rostock DE5OSROS | 1,022 | 8,741 | 149 | 280 | 61,026 |

Point blocks averaged 8.59 bytes, above the target. Total topology cost was 308,730 bytes for 236,322 input vertices after consecutive duplicate removal. This experiment does not establish usable depth coverage.

## Pacific review

The publication allowlist is [bathymetry.json](../config/bathymetry.json).
Approved here means permission to redistribute an independently generated
evaluation layer with [notices](../OSEA-NOTICES.md). It says nothing about
navigation, the accuracy of a depth, or the rights to the inputs of a
compilation if obtained separately. The generator samples no OSM geometry
when creating the standalone depth database. It uses only the geographic
tile grid and clips independent rasters. Distribute the separate licenses
and the ODbL geographic database together. Reassess rights before introducing
cross-database feature edits.

| Source | Decision and limits |
| --- | --- |
| [GA national](https://ecat.ga.gov.au/geonetwork/srv/api/records/7ff1f558-8ef4-427b-9696-007b76aab2c6) and [Perth](https://ecat.ga.gov.au/geonetwork/srv/api/records/61a348f7-077f-476a-b8a2-b8e3feb2a304) | Use the CC BY 4.0 2026 MSL compilation members. No standalone AHO data or TID-derived claims of direct observation. National inputs include coarse infill. Perth only covers approximately 110–116 E and 28–34 S. |
| [GBR](https://ecat.ga.gov.au/geonetwork/srv/api/records/0f4e635c-81ec-46d0-9c99-65e5fe0b8c01) | The 2017 record links to four overlapping November 2020 grids with approximate MSL. CC BY 4.0 is listed. Exclude this product. An accompanying Australian Hydrographic Service notice requires prior written consent for copying or electronic conversion of protected material. We cannot isolate those inputs. |
| [Peterborough to Port Fairy](https://ecat.ga.gov.au/geonetwork/srv/api/records/03bd98e0-ea5f-4071-bb4a-d87ec9232d5e) | CC BY 4.0 survey from 2018. Outside the priority Port Phillip area. Approved for contextual display of the pinned 2 m MSL COG, clipped to the geographic bounds in the official record. No blanket clearance for the AusSeabed inventory. |
| [NIED](https://kiyuu.bosai.go.jp/GtTM/) | Use CC BY 4.0 TwDB extracts of the Japan model. The [construction notes](https://kiyuu.bosai.go.jp/GtTM/GtTM作成手順.pdf) describe JGD2000, mixed 2005 and 2012 products, GEBCO 2019 infill and about 5 km of blending. Native vertical reference is unresolved. Suppress harbor detail and retain the source reference. |
| Original Cabinet Office grids, [J-EGG500](https://www.jodc.go.jp/data_set/jodc/jegg_intro.html), JAMSTEC and local surveys | No independently verified license, datum and improved footprint combination for a specific release. J-EGG500 is also smoothed at 500 m. No rights inferred from NIED's license. |
| [GEBCO 2026](https://www.gebco.net/data-products/gridded-bathymetry-data) | Public domain under the published terms. Use in evaluation only. Honor the [disclaimer](https://www.gebco.net/disclaimer). The nominal 15 arc-second spacing is no guarantee of accuracy. |

See [European depth supplements](europe-bathymetry.md) for sources and validation limits and the [consolidated OSEA source provenance and licenses](data-provenance.md) for the redistribution and display boundary.

### Priority Australian and Japanese follow-up inventory

Sydney Harbour records [2004](https://ecat.ga.gov.au/geonetwork/srv/api/records/a4aa1912-3bb2-4aa4-9940-315edb773630) and [1997](https://ecat.ga.gov.au/geonetwork/srv/api/records/e6ebf307-7bba-4310-85af-52b365b94868) explicitly grant CC BY 4.0, credit Geoscience Australia 2026 and document transformation to EGM2008. The delivered rasters are respectively 2 m and 16 m, negative elevations in metres, EPSG:4326 and partial valid-pixel footprints. Use the later, finer survey first, then fill valid gaps from the earlier model, keeping the original EGM2008 reference and dates. No soundings.

Use `python3 tools/ausseabed-inventory.py` to repeat the bounded metadata search across the coastal priorities. Verified discovery candidates include:
- Port Phillip [Drift Algae 2018](https://ecat.ga.gov.au/geonetwork/srv/api/records/812e35e0-850f-4f85-a5e1-9684c02aee2f), [TieLines 2021](https://ecat.ga.gov.au/geonetwork/srv/api/records/3eef52dc-fd4f-4c69-a81a-09668c514be8), [Portsea Hole](https://ecat.ga.gov.au/geonetwork/srv/api/records/3521a658-a106-41ab-9053-90d3bdf5c793).
- Darwin [Habitat Mapping](https://ecat.ga.gov.au/geonetwork/srv/api/records/4b73f17b-a020-4c07-ad1b-63ad8640b114), [Outer Darwin](https://ecat.ga.gov.au/geonetwork/srv/api/records/835497db-9f8a-4f62-ac1e-b9452c7ddbeb), [combined 2010/2011](https://ecat.ga.gov.au/geonetwork/srv/api/records/13e25bed-e904-8e8d-e053-10a3070a2e6d).
- [Cockburn Sound 2004](https://ecat.ga.gov.au/geonetwork/srv/api/records/dcd2f2ca-bf1e-4e57-b775-eee4195ac58f), [Northern Great Barrier Reef expedition](https://ecat.ga.gov.au/geonetwork/srv/api/records/55963a34-01ba-48e7-a011-f601a1452305), [Raine Island](https://ecat.ga.gov.au/geonetwork/srv/api/records/f153e8a0-97c2-492f-8472-d8a1369647fa), [Moreton approaches](https://ecat.ga.gov.au/geonetwork/srv/api/records/517bebf4-b382-4b89-bb18-ae19ff78c1d3). HIPP or AHO rights must be independently checked; no blanket admission.

The [complete Darwin Harbour 2010/2011 grid](https://ecat.ga.gov.au/geonetwork/srv/api/records/13e25bed-e904-8e8d-e053-10a3070a2e6d) grants CC BY 4.0 and its supplied metadata identifies a 1 m MSL combined multibeam grid in WGS84 / UTM 52S. The 12.1 GB member is never unpacked to disk. The acquisition adapter verifies its complete digest while streaming and retains original cells at 20 m intervals, preserving holes and MSL. This is a historical model and supplies no soundings. The 2015 Outer Darwin archive is 2.8 GB and remains excluded because this reviewed grid already covers the harbor priority without adding an unbounded raw-input burden.

The [AHO Hobart reference-surface record](https://ecat.ga.gov.au/geonetwork/srv/api/records/da5648c9-6847-45f1-83ed-9768a49a49ba) grants CC BY 4.0 and includes separate MSL, LAT and ellipsoid products. OSEA admits only the two published MSL GeoTIFF sites, pins their member hashes and records their custom ITRF2014 UTM reference. They are narrow 2021 calibration surfaces and do not imply harbor-wide coverage. The [Cairns reference-surface record](https://ecat.ga.gov.au/geonetwork/srv/api/records/40e8cbbe-df2a-4383-88f2-0215f3fe02e3) has equivalent CC BY metadata, but its public archive contains CARIS CSAR pairs instead of the GeoTIFFs described by the record. Current GDAL cannot decode those members, so Cairns remains on the national/regional fallback pending an open, reproducible raster member.

The [NIED Whole Japan](https://kiyuu.bosai.go.jp/GtTM/) HDF5 grid is 5,728,604,151 compressed bytes, with the published 68401 × 52201 grid. Pin bounded native-node windows by a north-first Float32 little-endian sample digest, checking both full coordinate axes, dimensions, registration, missing-data marker and source identity. The 127–128 E, 26–27 N Okinawa window has digest `2c90051d102a5fde85c79c4780bf7c49260ec2fc5ca800e8ada684e86a9e050d`. This is only one window of Whole Japan, not nationwide native-only coverage. The mixed CAO and GEBCO provenance and unresolved vertical datum remain explicit.

### Additional reviewed Australian public grids

| Product | Source-specific decision |
| --- | --- |
| [Port Phillip Drift Algae 2018](https://ecat.ga.gov.au/geonetwork/srv/api/records/812e35e0-850f-4f85-a5e1-9684c02aee2f), [TieLines Sandringham and St Leonards 2021](https://ecat.ga.gov.au/geonetwork/srv/api/records/3eef52dc-fd4f-4c69-a81a-09668c514be8), [Portsea Hole 2018](https://ecat.ga.gov.au/geonetwork/srv/api/records/3521a658-a106-41ab-9053-90d3bdf5c793) | CC BY 4.0, Deakin University. Reviewed the 2 m and 0.5 m historical DEMs; the two tie-lines and Portsea Hole are UTM zone 55S, EGM2008, other grid geographic EPSG:4326. Thin survey strips are not complete bay coverage. Reproject, resample, preserve EGM2008 and exclude positive elevations and missing pixels. |
| [Cockburn Sound 2004](https://ecat.ga.gov.au/geonetwork/srv/api/records/dcd2f2ca-bf1e-4e57-b775-eee4195ac58f) and [Rottnest Island 2010](https://ecat.ga.gov.au/geonetwork/srv/api/records/588aaa7f-d8f5-49dd-b367-e771e7da7644) | CC BY 4.0 from GA and CSIRO. Include the reprocessed May 2026 geographic EGM2008 2 m grids, including the two Rottnest members separately. Dated surveys are contextual models, not current official depths. |
| [Northern Depths of GBR 2020](https://ecat.ga.gov.au/geonetwork/srv/api/records/55963a34-01ba-48e7-a011-f601a1452305) | Explicit CC BY 4.0 grant for this distinct research expedition, not the 30 m GBR composite. 64 m MSL COG, valid pixels only; the archive covers a broad bounding rectangle but research tracks occupy a small fraction. Do not extrapolate across the rectangle. |
| [Moreton approaches SI1021](https://ecat.ga.gov.au/geonetwork/srv/api/records/517bebf4-b382-4b89-bb18-ae19ff78c1d3), [Gulf St Vincent North SI1008](https://ecat.ga.gov.au/geonetwork/srv/api/records/ccff6791-6278-46d1-960d-71651381febc) | AHO is the named rights holder; both metadata records explicitly identify these public 30 m MSL SDTP surfaces as CC BY 4.0, while stating that original higher-resolution surfaces have a restricted license. Approve the exact public GeoTIFF member only. Reject CSAR and separately obtained originals. This does not clear the earlier protected GBR compilation. |

The registry pins the SHA-256 of each complete source archive and every selected raster member. All ten rasters were opened and inspected at native resolution (single elevation band, negative depth sign, Float32, observed valid masks and NoData); retain their distinct vertical references rather than combining datum offsets. This is source validation, not completed regional release validation.

Kartverket's [marine terrain model product specification](https://register.geonorge.no/data/documents/Produktspesifikasjoner_Sj%C3%B8%20terrengmodeller_v2_produktspesifikasjon-kartverket-sjoterreng-20180604_.pdf) specifies 5 m and 25 m unrestricted terrain only outside the territorial sea, and 50 m as the coastal open product. A WCS layer name alone does not authorize finer coastal distribution. Do not attempt to fill Norwegian harbors with 5/25 m grids without an updated product-specific authorization.

[TrilaWatt 2015–2021](https://doi.org/10.48437/366eab-3640c8) has an explicit CC BY 4.0 DataCite rights record, credits Peter Milbradt and Diego Pineda, and describes 10 m annual Wadden Sea models in ETRS89/UTM32 and DHHN2016. Accept the 2021 Germany and Netherlands and 2020 Denmark annual GeoTIFF members; omit the 2022 prototype and separate source map layers. This is a more recent compilation than EasyGSH's 2016 edition, not an independent grant for every upstream survey.

Six further bounded WholeJapan native windows were independently downloaded and validated: Yaeyama, Miyako, Amami, Nagasaki west, Koshikijima and northern Ryukyu. Their exact sample hashes and bounds are in the registry. Preserve the mixed input lineage, unverified GtTM vertical reference and no-navigation warning.
