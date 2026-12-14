# Geography, mapping and attribution

## Source hierarchy

Both the reader and the producer were written here. The [merged BBN importer](https://github.com/bareboat-necessities/bbn-chartplotter/blob/1e7e8e896a4b999a47bc4fb5ef654a5d7f869c18/src/enc/openseamap.cpp), [provider notes](https://github.com/bareboat-necessities/bbn-chartplotter/blob/1e7e8e896a4b999a47bc4fb5ef654a5d7f869c18/docs/openseamap.md), [PR 91](https://github.com/bareboat-necessities/bbn-chartplotter/pull/91), [basemap acquisition](https://github.com/bareboat-necessities/bbn-chartplotter/blob/4bc65a8872ff308479375ab9c8fa2bb2f4228e05/src/charts/basemap_sources.cpp) and [visual evidence](https://github.com/bareboat-necessities/bbn-chartplotter/blob/4bc65a8872ff308479375ab9c8fa2bb2f4228e05/docs/basemap-visual-validation.md) informed the mapping and Venice tests. Only pinned OSM XML fixture snapshots are retrieved from that project.

* © [OpenStreetMap contributors](https://www.openstreetmap.org/copyright). The adapted geographic database is distributed under [ODbL 1.0](https://opendatacommons.org/licenses/odbl/1-0/). Attribute OpenStreetMap in visible maps and link the license. [OpenSeaMap](https://www.openseamap.org/) supplies the community seamark vocabulary. Monaco comes from [Geofabrik](https://download.geofabrik.de/). [BBBike](https://download.bbbike.org/osm/bbbike/) city PBFs for Stockholm, Helsinki and Rostock supplement referenced objects. XML and PBF inputs preserve OSM identity and source revision. Archive snapshots strip account names, IDs and changeset numbers.
* The [OSMSHP catalog](https://raw.githubusercontent.com/chartcatalogs/catalogs/master/OSMSHP_Catalog.xml) identifies the OpenCPN 2024.4 release valid April 20, 2024. [Pinned component list](../config/basemap.json) covers the five archives, and .shp, .shx, .dbf, .prj and .cpg files. Basemap validity and source observation dates are independent. API dates in the lock indicate acquisition. Each feature also retains its actual object timestamp.
* NOAA NCEI [ETOPO 2022](https://doi.org/10.25921/fd45-gt74), 60 arc-second global surface, is credited in the optional [bathymetric context manifest](../config/etopo.json). The model is used solely for an appearance flag. No elevations are distributed as soundings.
* IHO S-101 and S-65 remain IHO publications. No official catalogue, portrayal asset, signature or ENC is included.

## Edition and validation boundary

Target [S-101 Edition 2.1.0](https://registry.iho.int/productspec/view.do?idx=234), published November 2026. See [IHO standards](https://iho.int/standards-and-specifications) and [S-65 Annex B 2.1.0](https://iho.int/uploads/user/pubs/standards/s-65/S-65%20Annex%20B_Ed%202.1.0_FINAL.pdf), SHA-256 795721a39e6ee94d2e312899981422db343b090c8696d19b78202f8f924f3dc5. Clauses 2.5.9 of the DCEG and S-65 Table 2-4 concern scale. Annex B clauses 12.6 and 12.8 cover topmarks and lights.

**The signed final FC and final DCEG could not be retrieved.** During this build the registry connection failed and hosted TLS verification rejected the certificate. The GitHub signed archive available from IHO held 1.2.3. [The extracted subset](../config/bindings.json) is provisional, derived from [June 12 unsigned development XML](https://github.com/iho-ohi/S-101-Documentation-and-FC/tree/d0dcb87064bd3fefaaa13f93eb994bb5c93e8a8c/S-101FC/version%202.1.0) with SHA-256 e12e375325be38b2e40b68521c7ee85b6ed561071df31212d3a85b99aa88ea71. The DCEG consulted for unknowns was the March 10 clean approval text, SHA-256 5f365748c732ab15c39d1b03f80683baa5f46888f7e83564c464a5b44bd49689.

The manual standards workflow probes the registry. Independently verify the official download and signature, record the archive and XML hashes, run `python tools/catalogue.py FILE.zip > candidate.json`, compare to the subset, and review the final DCEG, geometry types and association roles before changing the verification flag. A matching edition string alone proves nothing. Each binding encodes minimum, maximum (0 for unlimited), and restricted enum IDs. The checker rejects unsupported attribute bindings into source preservation, flags missing mandatory values and keeps unknowns explicit. It cannot certify compliance.

## Composition

The regional worker resolves typed identities at the highest input revision in a disk-backed SQLite table. Equal revisions use the first locked source. Inputs marked `referencesOnly` supply missing geometry and revisions. Only tagged identities present in primary inputs can become candidates. The relation-members-v1 filter selects candidate relations from a sorted regional PBF and collects referenced ways, nodes and nested relations up to four levels. The lock records the regional source size, replication date, digest, derived subset digest and replay snapshot. The raw city file is unnecessary on replay. A regional PBF can itself end inside a relation. Such an incomplete object still fails resolution. Ways use referenced coordinates. Polygonization requires closed outer and inner rings and checks containment. At multiple nesting levels each hole belongs to its smallest enclosing shell. Resolving and subtracting those holes per shell preserves water inside islands and islands inside enclosing water. A missing reference or invalid ring rejects the object and enters the report. Unclosed lines supply no fill. Complete rivers, canals, basins, lakes and dock water areas are subtracted from each dissolved land surface before clipping. Explicit island polygons restore land. The remaining tile area is the water complement. Marina status and conservation designations create no water. Venetian Lagoon relation 3049430 must be present. Land at 12.340, 45.435 and water at 12.350, 45.410 are tested at all levels. Before clipping, the nested water of outer member 897157094 is checked at 12.1429278, 45.3405371. Overlapping contradictory OSM sources still require inspection.

The context buffer belongs to the build. Full shoreline distance uses a local WGS84 azimuthal equidistant projection, the nearest part of the whole footprint and a configurable 50 m band. Footprint size is unrestricted. Only building type, height, levels and material survive ordinary context filtering. Marine-purpose structures bypass it. Roads, farmland and unrelated commercial tags on unadmitted objects do not create chart records.

Water always has unknown depth. The community use of UnsurveyedArea says there is no accepted survey in this product. Each `osea:reducePattern` true value relaxes the preview stipple only when the padded tile is covered by finite, unmasked ETOPO samples below −200 m, Full land is absent throughout the 0.25° margin and admitted hazards do not intersect the margin. A separate coverage check requires the locked OSM map rectangles to cover the full margin and rejects unresolved references. It uses hazard geometry from the context before clipping. Four small Norwegian Sea extracts cover that margin. Missing context keeps stippling. Coarse cells can miss shoals and incomplete extracts can miss hazards. Never interpret the flag as navigability, measured depth, datum or surveyed status.

## Semantic profile

[The executable mapping](../tools/model.py) includes the source vocabulary and the complete v1 ladder. The attribute dictionary is a typed projection. Retained nautical sources keep all raw tags. Uncertain units, unknown enumeration strings, conditional restrictions and community depths remain available there. Reports count raw keys retained, standard or extension fields emitted, explicit unknowns, missing mandatory fields, excluded building keys and rejection reasons. These counters overlap. Source keys do not necessarily correspond one-to-one to output fields.

Mapping policy 2 distinguishes unspecified moorings from positively identified buoys, piles, bollards and dolphins. A ferry stop alone cannot establish a ferry route. The preservation report tests each key by removing it and comparing the mapped classes and attributes, with separate handling of contacts and names. A key with an observed effect counts toward `mappedSource`. The others count toward `unmappedPreserved`, which can include redundant tags. This is a conversion coverage metric. It cannot verify that a meaning has been translated correctly or that the source is complete.

| Input evidence | Representation |
|---|---|
| waterway=fuel, boat-oriented amenity=fuel or small-craft fuel_station | SmallCraftFacility category 13. Fuel type, contacts, hours, season and access remain raw. A pier or pontoon on the same object keeps a separate identity |
| leisure=marina or yacht harbour | HarbourFacility category 5. VHF, name, related services and member roles are retained. ContactDetails can be linked by AdditionalInformation |
| Protected area and explicit designation | RestrictedArea. Nature reserve 4, bird sanctuary 5, fish sanctuary 22, ecological reserve 23. Unspecified protection never implies PSSA |
| Explicit prohibitions | Anchoring 1, fishing 3, entry 7, motorized vessels 42, speed restriction 27. Conditional source text remains literal. Unknown restriction is [null] |
| Lateral or cardinal aid with topmark | Structure class with topmark complex attribute. Daymark is a separately mapped feature. Attached lights use StructureEquipment where supported |
| Numbered light sectors | LightSectored with repeated sectorCharacteristics, lightSector, sector limits, bearings, colors, rhythm and nominal range where understood. 10 NM is the major-light threshold |
| Bridge and span | BridgeAggregation links spans. Only explicitly marine fields populate clearance values. Road maxheight is source-only |
| Other nautical detail | Standard names where applicable, otherwise osea:Nautical, osea:Water, osea:Shoal or osea:Mooring. Unsupported information is inspectable |

The extension namespace version is 1. `osea:incomplete` lists missing mandatory fields. `osea:coLocated` joins different components on the same object without claiming a standard relationship. `osea:information` contains locally addressable contact records. Separate OSM entities linked only by proximity are never assumed to have a business relationship. A feature name is mapped when its language is explicitly known. The generic name is always readable on retained nautical objects.

## Approach marks and names

Point lights, beacons and navigation buoys compete for visibility with other
aids within 600 m. A light and its structure count as one OSM object. Major
lights rank first, followed by nominal range, light presence and mark type.
The OSM key breaks ties. The first three local ranks have minimum scale
denominators of 119,999, 59,999 and 44,999. A larger existing denominator
still wins. Rocks, cables, piers and unlit moorings cannot displace those
marks. A dense cluster still reveals its remaining members at closer scales.

Named cities and towns provide orientation without importing administrative
boundaries. Named islands and water areas at least 350 m across receive a
scale based on their extent, even in a busy port. The placement decision
stays with the renderer. Publication requires regenerating the affected tiles.

## Visibility

The denominator is inclusive. A larger scale denominator than scaleMinimum hides the row. Zero query scale bypasses filtering. Foundation surfaces stay loaded independently. The starting ladder positions are 29,999 for local detail, 59,999 for hazards, 89,999 for most aids, 119,999 for facilities and principal waterways, and 349,999 for selected routeing features. Context comes from a spatial tree of pre-clip anchors. The 600 m neighborhood excludes buildings. Isolation adds one rung. Every eight neighbors and stable ID rank above four reduce the position by up to four rungs. An extent above 600 m and 5 km each adds one. Long-range lights receive a floor of 349,999 or 499,999 from 20 NM. Buildings use 7,999. Local ferry variants are capped at 17,999 or 44,999. Apply the assembly maximum to every component before tiling. This coordinates all fragments and preserves the unfiltered catalog for inspection. Cross-window context is only as complete as the locked source extracts.
