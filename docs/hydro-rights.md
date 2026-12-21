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
| [BSH INSPIRE seabed grids](https://gdi.bsh.de/en/feed/Elevation-Bathymetry.xml) | Separate open feed updated 2026-08-28. [dl-de/by-2-0](https://www.govdata.de/dl-de/by-2-0) permits modification and redistribution with source, licence, dataset link and change notice. Required credit is “Quelle: Bundesamt für Seeschifffahrt und Hydrographie”. | Potential terrain context. Neither inspected grid identified a vertical reference or vertical units. EPSG:25832 describes the horizontal coordinates. Do not assign LAT, MSL or SKN from the projection. No surveyed soundings. |
| [BAW EasyGSH-DB](https://coast.baw.de/easygsh/EasyEN_DownloadG.html) | [CC BY 4.0, Bundesanstalt für Wasserbau](https://nokis.mdi-de-dienste.org/trefferanzeige?docuuid=d71ca8f4-4226-40ac-99e5-2e45388f92e5). German Bight, modeled annual bathymetries and isolines through 2016. | Historical morphology only. Especially sensitive to sediment changes near the Elbe and Wadden Sea. |
| [BAW Trave DGM](https://doi.org/10.48437/0bda38-efde51) | [CC BY 4.0 metadata](https://api.datacite.org/dois/10.48437/0bda38-efde51). Interpolated 1991–2023 echo surveys around Lübeck, Travemünde and Lübeck Bay. | Candidate for a Baltic model layer after datum and no-data checks. The 2023 edition includes older observations. |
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
