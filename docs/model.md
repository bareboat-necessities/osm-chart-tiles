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

The manual standards workflow probes the registry. Independently verify the official download and signature, record the archive and XML hashes, run `bash tools/bindings.sh FILE.zip > candidate.json`, compare to the subset, and review the final DCEG, geometry types and association roles before changing the verification flag. A matching edition string alone proves nothing. Each binding encodes minimum, maximum (0 for unlimited), and restricted enum IDs. The checker rejects unsupported attribute bindings into source preservation, flags missing mandatory values and keeps unknowns explicit. It cannot certify compliance.

## Composition

The regional worker resolves typed identities at the highest input revision with a sparse coordinate index and memory-mapped revision journals. Equal revisions use the first locked source. Inputs marked `referencesOnly` supply missing geometry and revisions. Only tagged identities present in primary inputs can become candidates. The `relation-member-subset` filter selects candidate relations from a sorted regional PBF and collects referenced ways, nodes and nested relations up to four levels. The lock records the regional source size, replication date, digest, derived subset digest and replay snapshot. The raw city file is unnecessary on replay. A regional PBF can itself end inside a relation. Such an incomplete object still fails resolution. Ways use referenced coordinates. Polygonization requires closed outer and inner rings and checks containment. At multiple nesting levels each hole belongs to its smallest enclosing shell. Resolving and subtracting those holes per shell preserves water inside islands and islands inside enclosing water. A missing reference or invalid ring rejects the object and enters the report. Unclosed lines supply no fill. Complete rivers, canals, basins, lakes and dock water areas are subtracted from each dissolved land surface before clipping. Explicit island polygons restore land. The remaining tile area is the water complement. Marina status and conservation designations create no water. Venetian Lagoon relation 3049430 must be present. Land at 12.340, 45.435 and water at 12.350, 45.410 are tested at all levels. Before clipping, the nested water of outer member 897157094 is checked at 12.1429278, 45.3405371. Overlapping contradictory OSM sources still require inspection.

The nearest part of a building footprint determines whether it falls within 200 m of the Full shoreline. An eligible footprint stays whole even if part extends farther inland. An ordinary building needs more than 100 m of clearance from every other building footprint, measured between polygons before clipping. The padded spatial index includes neighbours beyond the shoreline band and across cell edges. Explicitly tagged places of worship, visitor attractions, towers, lighthouses, windmills, watermills, observatories, planetariums, rescue stations, museums, galleries, historic structures, cemeteries, hospitals, civic and government services, schools and campuses, cultural venues, stadiums, banks, transport facilities, courts and prisons are exempt from the clearance test. Only building type, height, levels, material and qualifying category tags survive context filtering. The designation can be on the footprint, on a point strictly inside it, or on a site polygon covering the entire footprint, including a multipolygon campus. A nearby point, a point in a courtyard hole, or partial overlap does not qualify. Site names, addresses and other tags are never copied onto the building. Marine-purpose structures bypass it. Road lines are cut to the applicable class band, including crossings where both endpoints lie outside it. The overall road cap is `roadMetres` in `europe.json`. Class limits use `minorRoadMetres` in `translation.json`. Distances use local WGS84 meridian and parallel lengths. The road subdivision stops within half a metre of the threshold in this local projection.

Mapping policy 5 retains spot elevations on land, named water bodies, beaches, near-shore caves and historic landmarks. Distance is a proxy for visibility from the water. The defaults include cave entrances within 500 m, churches and fortifications within 3 km and airports and runways within 5 km. Administrative island boundaries can carry names without changing the land mask.

Water always has unknown depth. Each public band carries `UnsurveyedArea` independently of SCAMIN, with `osea:reducePattern` set to false. Keep the Partially Unsurveyed pattern visible beneath thematic features such as lakes, canals and fairways. The private working cells can still record a deep-water preview hint from ETOPO and the surrounding hazard checks. Publication clears that hint because modeled depth supplies no survey evidence.

## Semantic profile

[The C++ mapping](../generator/model.cpp) uses a [versioned vocabulary and scale ladder](../config/translation.json). The attribute dictionary is a typed projection. Retained nautical sources keep all raw tags. Uncertain units, unknown enumeration strings, conditional restrictions and community depths remain available there. Reports count raw keys retained, standard or extension fields emitted, explicit unknowns, missing mandatory fields, excluded building keys and rejection reasons. These counters overlap. Source keys do not necessarily correspond one-to-one to output fields.

Mapping policy 3 distinguishes unspecified moorings from positively identified buoys, piles, bollards and dolphins. A ferry stop alone cannot establish a ferry route. The translator counts direct, recognized keys for typed marks, lights, clearances, names, topmarks and contact records in `mappedSource`. The others count toward `unmappedPreserved`, which can include redundant tags. This is a conversion coverage metric. It cannot verify that a meaning has been translated correctly or that the source is complete.

| Input evidence | Representation |
|---|---|
| Named islands, islets and archipelagos | LandArea or IslandGroup with the local label on its owning tile |
| Beach, cave entrance or elevation point | LandRegion with beach material or cave category, or LandElevation with a signed elevation in metres |
| Anchorage and mooring field | AnchorageArea and MooringArea. An explicit anchoring ban is a separate RestrictedArea |
| Seabed material | SeabedArea with repeated surfaceCharacteristics. Beach sediment alone supplies no seabed information |
| Church, castle, fort, airport and runway | Landmark, FortifiedStructure, AirportAirfield and Runway with source tags |
| waterway=fuel, boat-oriented amenity=fuel or small-craft fuel_station | SmallCraftFacility category 13. Fuel type, contacts, hours, season and access remain raw. A pier or pontoon on the same object keeps a separate identity |
| leisure=marina or yacht harbour | HarbourFacility category 5. VHF, name and related services are retained. ContactDetails can be linked by AdditionalInformation |
| Protected area and explicit designation | RestrictedArea. Nature reserve 4, bird sanctuary 5, fish sanctuary 22, ecological reserve 23. Unspecified protection never implies PSSA |
| Explicit prohibitions | Anchoring 1, fishing 3, entry 7, motorized vessels 42, speed restriction 27. Conditional source text remains literal. Unknown restriction is [null] |
| Lateral or cardinal aid with topmark | Structure class with topmark complex attribute. Daymark is a separately mapped feature. Attached lights use StructureEquipment where supported |
| Numbered light sectors | LightSectored with repeated sectorCharacteristics, lightSector, sector limits, bearings, colors, rhythm and nominal range where understood. 10 NM is the major-light threshold |
| Bridge and span | BridgeAggregation links spans. Only explicitly marine fields populate clearance values. Road maxheight is source-only |
| Other nautical detail | Standard names where applicable, otherwise osea:Nautical, osea:Water, osea:Shoal or osea:Mooring. Unsupported information is inspectable |

The extension namespace version is 1. `osea:incomplete` lists missing mandatory fields. `osea:coLocated` joins different components on the same object without claiming a standard relationship. `osea:information` contains locally addressable contact records. Separate OSM entities linked only by proximity are never assumed to have a business relationship. The local OSM name becomes the default featureName with nameUsage 1. A distinct English spelling has nameUsage 2. Use the language of an unambiguous matching name tag or [ISO 639-2 und](https://loc.gov/standards/iso639-2/faq.html) when the language is undetermined. Other source spellings remain inspectable. Ordinary building footprints keep their restricted tag list. Clients should label owned features using the default feature name, including islands carried by named LandArea features. Surface fills have no feature names.

## Approach marks and names

Visibility policy 7 raises the visibility of named islands and water bodies according to their extent. The Balearic pilot checks the five main island names at 1:100,000 and 1:250,000. Ordinary road segments have separate scale limits by road class and do not participate in local aid ranking.

The generator ranks point lights, beacons and navigation buoys against other
aids within 600 m. A light and its structure count as one OSM object. Major
lights rank first, followed by nominal range, light presence and mark type.
The OSM key breaks ties. The first three local ranks have minimum scale
denominators of 119,999, 59,999 and 44,999. A larger existing denominator
still wins. Rocks, cables, piers and unlit moorings cannot displace those
marks. A dense cluster still reveals its remaining members at closer scales.

Named cities and towns provide orientation without importing administrative
boundaries. City names can appear through 1:1,499,999 and town names through
1:699,999. Named capitals reach 1:4,999,999. Primary labels retain the source UTF-8 spelling. The name list carries supported local and translated variants. Original language keys remain in source attributes. The renderer controls final label placement. Publishing these
changes requires regenerating the affected tiles.

## Public band selection

The publisher applies [passage visibility](../generator/passage.cpp) to individual features in the verified regional cells. During Coastal selection it records the highest promoted SCAMIN in each source block. Overview and General use this index to find short fragments in blocks shared with less prominent objects. Each row must still qualify independently. Routes retain clipped paths, original boundary strokes and a single label owner. Major light assemblies keep their linked structures, equipment, sectors, colours and rhythms. A long-range sector on a buoy alone does not qualify.

The public catalog records `passagePolicy` 2. The following inclusive denominators extend the original local visibility where needed.

| Visible through | Selected marine features |
| ---: | --- |
| 1:10,000,000 | Explicit major lights, lighthouses with a reported range of 20–100 NM, traffic separation, inshore traffic zones, deep-water, recommended and two-way routes |
| 1:5,000,000 | Other lighthouses with a reported range of at least 10 NM, named or prominent fairways, waterways tagged for ships or CEMT IV–VII, and prominent boating axes or named tideways |
| 1:2,000,000 | Other fairways, navigation lines, CEMT I–III waterways, boat-accessible channels and regional named tideways |
| 1:700,000 | Shorter named boating and tidal axes, and named bays |

Local streams and ferry variants retain their own selection rules. A visible axis conveys mapped geometry only. No route, name or lighthouse sector supplies a water area or a depth.

### Dense waterfronts

[The compiled city list](../generator/dense_cities.inc) provides centres and search radii for the European grid. A location qualifies only if the nearby waterfront actually has dense development. The publisher counts simple building footprints by the centre of their bounding box in a 5 × 5 neighbourhood of 40 m bins. Within the radius of a listed city it requires at least 24 footprints. Outside those radii, 40 footprints qualify independently. This lets unlisted canal towns qualify while leaving quiet stretches inside cities alone.

The [frontage selector](../generator/frontage.cpp) samples real shoreline segments at intervals up to 2 m. It tests the perpendicular in both directions and keeps the first wall hit on each side within 80 m. A gap or a bend can expose another building. The decision is made once on the corrected Full shoreline before choosing which of those buildings are visible at each scale. Both detail bands share that selection. The existing SCAMIN and geometry of each retained feature stay intact.

Ordinary, unlinked single-ring context buildings shorter than 9 m along both bounding axes can be omitted. The publisher protects complex footprints, seamarks, linked features, designated landmarks, marine structures and buildings within 80 m of a cell edge. Dense frontage screening requires a real shoreline. The class-specific road search still applies. Unnamed minor context roads can be omitted unless they carry a reference, seamark, crossing or marine tag. The regional sources retain records that pass the clearance and shoreline checks. The frontage and size filters apply during band publication.

Harbor always includes every retained block, including navigation features with very local SCAMIN. Approach uses a shared vertex mask derived by topology-preserving coverage simplification with a tolerance of 0.000045°. Harbor uses the full regional surface.

The list uses Natural Earth populated places from [the pinned geography archive](../config/geography.json). It includes national capitals and places with `pop_max` of at least 25,000 whose search circle overlaps a planned public coastal or inland cell. The search radii are 5 km, 8 km from 200,000 and 12 km from one million. They describe the area to test for density. To refresh after a geography or source-grid update, install GDAL command-line tools and run these commands from the repository root.

```sh
bash tools/dense-cities.sh cache/geography > cities.inc && mv cities.inc generator/dense_cities.inc
```

The C++ build checks ranges, ordering and duplicate entries. Regular builds read the checked-in table offline.

### Shorelines and reference geography

Bands 1–3 use OpenCPN OSMSHP Crude, Low and Medium respectively. Coastal also simplifies thematic water polygons and their strokes together, preserving cell boundaries and reverting invalid reductions. The publisher simplifies each complete input record at 0.006°, 0.0015° and 0.00045° respectively before clipping, then reconstructs complementary land and unsurveyed water. The catalog's surface ordinals 0–2 identify the three levels of generalization. For mapped water areas, the publisher intersects the polygons with the resolved Full water in each working cell to preserve island exclusions. It retains components of at least eight squared tolerance units, simplifies each mask at one quarter of the band tolerance and dissolves the fragments before subtracting them from land. The water fill is the resulting land complement. Smaller water bodies and narrow channels can still disappear at broad scales. Approach and Harbor share the same regional Full frame with local OSM water and island corrections. Named river and canal axes use the retained OSM paths.

Overview and General supplement the coastal inventory with [Natural Earth](https://www.naturalearthdata.com/) public domain data. The publisher verifies the SHA-256 of every [reference archive](../config/geography.json) and records versions, hashes and source counts in the chart catalog. Supplementary IDs use `ne/<layer>/<ne_id>`. Land boundaries are clipped lines carrying the general Natural Earth `featurecla` designation. Country-specific `FCLASS_*` views are omitted. They imply no maritime jurisdiction. Marine, lake and regional polygons supply only label positions. When a nearby OSM name matches a supplementary label, the OSM label keeps the broader visibility range. Country labels and national capitals may be well inland. Heights use metres from the elevation point source.

## Visibility

The denominator is inclusive. A larger scale denominator than scaleMinimum hides the row. Zero query scale bypasses filtering. Foundation surfaces stay loaded independently. The starting ladder positions are 29,999 for local detail, 59,999 for hazards, 89,999 for most aids, 119,999 for facilities and principal waterways, and 349,999 for selected routeing features. Context comes from a spatial grid of pre-clip anchors. The 600 m neighborhood excludes buildings. Isolation adds one rung. Every eight neighbors and stable ID rank above four reduce the position by up to four rungs. An extent above 600 m and 5 km each adds one. Long-range lights receive a floor of 349,999 or 499,999 from 20 NM. Since coastal policy 3, ordinary shoreline buildings use the larger dimension of the complete footprint. The minimum sizes in metres are 0, 6, 10, 16, 30, 65 and 130 for thresholds 7,999, 11,999, 17,999, 29,999, 44,999, 59,999 and 89,999 respectively. Named islands, headlands and sea areas get a floor of 44,999, raised by one rung at each of 100, 350, 800, 1,800, 5,000, 10,000, 25,000, 50,000 and 90,000 metres. Named rivers, canals and tideways start at 44,999 and rise at 150, 400, 1,000, 2,500, 6,000, 15,000, 40,000 and 100,000 metres. This keeps local geography legible in dense harbors. Local ferry variants are capped at 17,999 or 44,999. Apply the assembly maximum to every component before tiling. This coordinates all fragments and preserves the unfiltered catalog for inspection. Cross-window context is only as complete as the locked source extracts.


## Inland feature admission

The regional generator filters River and Canal roles before indexing channels for context. CEMT classes I–VII, affirmative boat, motorboat, ship, sailboat or navigable tags, mapped fairways, locks and resolved motorboat or waterway route members can retain narrow channels. The unofficial [CEMT class 0](https://wiki.openstreetmap.org/wiki/Key:CEMT) retains recreational waterways at local scales when access permits. Canoe access alone and a stream name do not qualify. Access restrictions remain in source tags. A width estimate supplies neither surveyed depth nor permission to navigate.

The named recreational canals in `recreationalCanals` keep their chart features even at narrow mapped widths. Access, disuse, seasonal and drainage exclusions still apply to this name-based rule. Width thresholds apply only to channel features. A width tag on a lake or reservoir does not turn it into a river. Streams on resolved navigation routes can qualify through the route even when they lack an individual navigation tag.

For an unclassified river the generator reads width in metres or feet. When absent it takes the median of twice the nearest bank distance at five equally spaced positions along the way. This underestimates width on off-centre lines. The polygon fallback uses twice the area divided by perimeter. A 30 m reach qualifies independently. Narrower reaches can qualify at boating facilities or through connections. Named canals of unknown width retain local detail. A 15 m reach may join an established endpoint directly. A gap of at most 2 km between distinct retained endpoints can span multiple ways. Unclassified widths below 10 m are excluded. These decisions use the padded regional input and can miss connections beyond its edges.

The six entries in `config/translation.json` under `riverWidthsMetres` set the first visible scale for qualifying inferred channels. The defaults are 500, 150, 50, 25, 15 and 10 m at denominators of 5,000,000, 2,000,000, 700,000, 200,000, 65,000 and 15,000 respectively. Unknown-width connectors use Harbor visibility. Explicit navigation features retain their own scale rules. Rebuild regional cells before publishing bands to apply these changes.

The land and water partition retains minor riverbanks. Small isolated inland waters are filtered before composition. Excluded banks cannot attract ordinary waterfront roads and buildings. Independent hazards, restrictions and aids retain their own roles.

Resolve complete shell and hole relationships before any in-water test. Noding a closed network may fix a pinch point. For individually valid rings with shared segments, a structure-based repair must produce valid polygonal output with relative area change below 0.01% (absolute tolerance 1e-10 square degrees). Reject missing references and open networks. Large polygons use a temporary clip 0.005° beyond the context halo and retain their original extent, area and anchor. Temporary edges are always outside the finished tile.

A candidate directly in water or intersecting a mapped channel passes a water-context test regardless of distance from shore. The ordinary building band still applies. A stone in water keeps the extension `osea:CoastalRock` without asserting its depth or surveyed status. A power or telecom cable crossing water without explicit vertical placement is preserved as `osea:CableCrossing`. A submarine cable tagged on a node remains an inspectable `osea:SubmarineCablePoint`. The mapped cable way supplies the `CableSubmarine` curve. A negative OSM layer alone does not establish a submarine installation or a depth. Other source-only kinds include `osea:CoastalCliff`, `osea:ShoreSediment`, `osea:IntertidalArea`, `osea:Waterway`, `osea:Ford`, `osea:Whitewater`, `osea:DiveSite`, `osea:PaddleAccess` and `osea:FishingSite`. A fuel location in water or a fuel building inside the shoreline band with no confirmed marine service remains `osea:FuelLocation`. It carries no assumption about boat access. Underwater rocks, wrecks, obstructions, shoals, context rocks and rapids have a scale floor of 44,999, reduced to 29,999 with 32 or more neighbours. A charting client may hide retained features independently of scaleMinimum.

## Inland lakes and roads

The generator measures mapped lakes, ponds and reservoirs before tile clipping, excluding polygon holes. It drops isolated water below 1 hectare and unnamed water below 5 hectares. Retained ordinary features under 50 hectares start in Harbor and those below 500 hectares start in Approach. Larger waters keep their normal scale rules. This controls features and labels. All retained water contributes to the detailed surface shared by Approach and Harbor. A separate basemap can already contain water.

Boating access, retained channel connections, tidal water, intersecting marine facilities, crossings, restrictions and hazards protect water. The first pass uses square metres in `lakeAreasMetres2` and leaves untyped water and polygons wider than the available context for composition.

For Approach and Harbor, `isolatedLakes` ranks the combined Full basemap and OSM water by connected basin area. It fills disconnected ponds and lakes under 10 hectares even near larger water, subject to the safeguards below. It then targets the smallest 65% of remaining eligible basins in each quarter-degree cell. Fractional quotas are distributed deterministically across the grid. For this second step a basin must be under 50 hectares and over 1 km from water reaching the padded window boundary or covering at least 50 hectares. This is a conservative proxy for distance from open water. It does not establish navigability.

The filter keeps basins with islands, waterway or nautical evidence, ambiguous overlapping features, and those within the road or building search distance of a cell edge. It fills selected basins before selecting nearby roads and buildings, including holes present only in the Full basemap. Public catalog evidence reports `isolatedLakeCandidates` and `isolatedLakesRemoved` per affected cell. Bands 1–3 retain their independent generalized basemaps.

The shoreline limit for motorways through secondary roads, referenced routes and marine crossings remains 200 m. The `minorRoadMetres` limits are 100 m for tertiary roads, 50 m for residential, unclassified and living streets, and 30 m for remaining minor roads. The configured overall limit still applies. Ordinary roads keep names, class, access, references and marine crossing tags. Lane, traffic, surface and editing details are omitted.
