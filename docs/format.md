# OSEA 3 scale charts

The public entry point is `tiles-europe-catalog-v3/catalog.json`. The catalog contains format 3, schema 3 and the exact ordered [band definitions](../README.md#what-is-available). The exclusive lower bound is `above`. A zero scale selects band 6 for inspection. The landmark and nautical data are community contributions for evaluation only. All water is unsurveyed.

Each tile ID is `b<band>_<westE7>_<southE7>.osea`. Coordinates must be aligned to the band grid. The tile record supplies display reach, count, digest, pack, offset and length. The asset supplies the band, SHA-256, byte count and URL under `tiles-europe-v3-<latitude>-<longitude>`. A pack contains exactly one band from one 15° square. Active slices in catalog order partition the complete pack. The body contains a single surface frame followed by independently compressed thematic frames with SCAMIN greater than the band's lower bound. The header contains OSEA, little-endian uint16 version 3 and uint16 band number, then the same E7 bounds, block count, directory and E7 path encoding used in source production. The surface's directory level is zero. The display scale selects the tile before frame decoding.

The optional metadata fields `geography`, `broadSurface` and `detailSurface` identify the reference archives, Full-derived shore tolerances for the broad bands and corrected regional Full frame used for Bands 4–6. The `surface` numbers in the public band table remain stable level identifiers. Supplementary reference records have `ne/<layer>/<ne_id>` IDs, a source tag and an empty OSM revision tuple.

The European publisher sets `publicBounds` to `[-30,30,60,75]` in degrees. Tile origins include the west and south edges and exclude the east and north edges. Neither padded display reach nor a feature crossing the boundary creates an additional tile. `sourceCellCount` and `sourceRegions` describe only the quarter-degree cells within these bounds.

The public catalog sets `frontagePolicy` to 1. For affected detail tiles, `omittedBuildings` records the number of ordinary footprints removed by [waterfront selection](model.md#dense-waterfronts). A missing count means zero. `features` counts only the published thematic records. Publication checks the previous display bounds and the sum of retained and omitted records when first applying this policy to identical inputs. Subsequent identical-input runs must match both counts separately.

The regional pipeline uses multi-resolution working cells to check seams and preserve original records. Its index hash is recorded as `sourceCatalogSHA256`. Only the generator and its internal test utilities consume working cells.

## Public frame payload

Every public frame is a separate checksummed Zstandard stream. Its definite-length CBOR root is `[3, strings, rows]`. Version 3 must match both the tile header and the payload marker. Each selected frame is self-contained. A full verification decodes every frame. A query can omit whole frames by scale, surface selection or display envelope.

The [vocabulary](../include/osea/vocabulary.hpp) assigns explicit unsigned IDs per domain. IDs are append-only. Encode a known symbol as a positive CBOR integer. For an unlisted spelling use `[0, index]` where the index identifies a string in this frame, starting at zero. Bare zero, invalid indices, unknown positive IDs, duplicate keys after expansion and duplicate numeric assignments are errors. The wire encoding is independent of the C++ enum layout. CBOR uses the shortest available unsigned integer encoding.

The standalone reader exports the [producer and product identities](../include/osea/identity.hpp) and all five vocabulary domains. `Feature::classCode` and `Association::code` carry the typed IDs alongside the original text. Known spellings in a literal escape resolve to the same IDs. Future spellings remain `Literal` with their exact text. Consumers can use `vocabulary::spelling` for attribute and source keys. Catalog IDs are separate from wire codes.

| Row position | Meaning |
|---|---|
| 0 | Feature ID as text |
| 1 | Class symbol |
| 2 | Flat alternating attribute symbols and typed values. Nested keys stay literal. Absent keys and explicit nulls are distinct. |
| 3 | Flat alternating source symbols and string indices. OSM values retain their original spelling and script. |
| 4 | Flat alternating association symbols and target IDs, preserving order |
| 5 | Revision provenance |
| 6–7 | E7 anchor pair or null, followed by the ownership boolean |
| 8–9 | E7 delta paths and real shoreline edges using the path rules below |
| 10 | Visibility reason as `[0, index]` or `[reasonID, extent]` |

A coded reason expands to its prefix followed by ` extent <extent>m range 0.000000NM` with the extent in unsigned decimal. Any other spelling uses a literal. Each thematic frame has one exact unsigned SCAMIN in its directory. The encoder checks equality before omitting that attribute. The reader reconstructs it and rejects an explicit second value. Surface attributes remain independent. The directory's thematic row sum must match the catalog feature count.

The reader charges expanded string references and values to a per-frame metadata budget. Geometry has separate coordinate, path and frame limits. The generator decodes the selected working rows first and compares every ordered public feature with that baseline before compression. This includes surfaces and unchanged Berthing rows. It verifies completed pack and tile digests with the public reader before writing the stable catalog. The first public snapshot also checks source cells and tile identities against the previous release, including feature counts and display bounds when both source catalog hashes agree.

## Regional working format

The OCT project uses **.osea** for a geographic tile and **.pack** for a transport file. All binary header integers are little endian. Coordinates are signed WGS84 longitude and latitude in units of 10⁻⁷ degrees, also called E7. The schema version is 1. No serialized C++ layout, platform pointer, dictionary or renderer state is required.

### Coverage and addressing

Grid edges are multiples of 2,500,000 E7. West and south are inclusive. North and east are exclusive for point ownership. When rounding a computed anchor would move it across the east or north edge, the encoder clamps it to the final E7 coordinate of its original cell for all fragments. Both fragments of a cut path retain the shared endpoint. A line on an edge belongs to the northern or eastern tile. The logical name is `<westE7>_<southE7>.osea`. Regional samples are inside Europe. Wrapping and polar caps are outside the profile. Query bounds use closed intersection to find potential display hits.

The UTF-8 JSON catalog includes format, schema, extensions, mapping and scamin versions, grid spacing, generation, attribution, sources, basemap components, optional ETOPO, compression, availability, tiles and assets. A generation is the SHA-256 of the canonical sorted compact JSON without the generation key, with UTF-8 characters and one LF. The hosted generator records its commit in `generatorRevision`. A local run without GITHUB_SHA writes null. Each immutable asset name starts with its lowercase SHA-256. The stable entry contains the same bytes as the immutable catalog. The pack is a concatenation of exact tile bytes. The external index is the catalog. Each tile record includes a pack filename, URL, byte offset relative to the start of the pack, length, SHA-256 of that slice, name, bounds, display bounds and region. Read the half-open byte interval [offset, offset + length). No archive decompression is needed for other cells.

`available` indicates a built window. `empty-nautical` has a verified surface with zero nautical rows. `unbuilt` denotes regions deliberately omitted from the run. `unavailable` is the default outside configured samples. Failed regions produce an error report and cannot replace earlier verified cells. A pending region without earlier tiles is unavailable. None of these states certifies clear water.

### Geographic releases

The public scale catalog lists a release for every chart pack. For a tile with southwest corner `(west, south)`, use `15 * floor(south / 15)` and `15 * floor(west / 15)` for the area origin. Format latitude then longitude as unsigned whole degrees preceded by `n` or `s`, then `e` or `w`. Zero uses `n0` and `e0`. For example, longitude −0.25° and latitude 50° give `tiles-europe-v3-n45-w15`. Each quarter-degree cell belongs to exactly one area. Display reach and worker grouping do not affect placement.

The generator reads its separate working index from `tiles-europe-build-v2/catalog.json`. Source packs use 15° longitude strips. Both the working tile and its asset specify `https://github.com/bareboat-necessities/osm-chart-tiles/releases/download/tiles-europe-build-v2-<longitude>/<sha256>.pack`. The example above uses `tiles-europe-build-v2-w15`. Writers target 32 MiB per pack, allowing a single larger tile up to 96 MiB. Source snapshots and preservation reports share the build index release. Installed files share a flat directory keyed by digest.

### Reuse across releases

A later catalog can keep some tiles of an immutable pack while other tiles move to a different pack. Optional `assets[pack].unused` is the sorted list of maximal unreferenced intervals as `[byteOffset, byteLength]` pairs. An absent field is an empty list. Offsets refer to the original pack. Every byte must belong either to one active interval or to a declared unused interval. The reader rejects overlaps, out-of-bounds slices and undeclared gaps. Never discover tiles by scanning a pack. The catalog is authoritative. A complete download of a retained pack can include superseded bytes.

The publisher requires the current mapping, SCAMIN policy, binding digest and stored edge signatures. Updates reuse packs by their original hashes.

## Tile header and block directory

The fixed header is 28 bytes, using the little-endian layout `<4sHH4iI`.

| Offset | Type | Field |
|---|---|---|
| 0 | 4 bytes | ASCII OSEA |
| 4 | u16 | Format 1 |
| 6 | u16 | Schema 1 |
| 8 | 4 × i32 | west, south, east, north in E7 |
| 24 | u32 | Number of 36-byte directory entries |

Immediately following are entries encoded by `<BBHI4iIII`.

| Offset | Type | Field |
|---|---|---|
| 0 | u8 | Surface 0 or thematic 1 |
| 1 | u8 | Level 0–4 for surfaces or 0 for thematic blocks |
| 2 | u16 | Row count, 1–2 for surfaces and 1–64 otherwise |
| 4 | u32 | Common scaleMinimum denominator, zero for surfaces |
| 8 | 4 × i32 | Display envelope in E7 including symbol or sector reach |
| 24 | u32 | Frame offset from start of tile |
| 28 | u32 | Compressed byte length |
| 32 | u32 | Uncompressed byte length |

Ordered frames follow without gaps or trailing bytes. Each is a single Zstandard frame with a declared content size and checksum. Entries 0 through 4 cover Crude, Low, Medium, High and Full respectively. For denominators from 10,000,000, 1,500,000, 350,000, 90,000 and below 90,000, select the corresponding level. Thematic rows are sorted by descending scaleMinimum, anchor and ID. This separates overview surfaces and lets queries skip hidden blocks. Feature geometry has one resolution. The directory is a flat spatial index, and feature IDs are filtered after decompressing candidate blocks.

## Working frame payload

Use definite-length canonical CBOR. Integers are mathematical values using standard CBOR byte order. A payload is the array `[strings, rows]`. Interned strings are zero-based references into this block alone. Every row has 11 positions.

| Position | Value |
|---|---|
| 0 | Stable semantic ID as text, formed from n, w or r plus OSM ID, feature class and optional light component. Surface IDs use tile ID and class |
| 1 | Interned class code |
| 2 | Typed attribute map. Complex values are maps, repeated values are arrays, null is explicit unknown, absent keys remain absent |
| 3 | Source dictionary of [interned key, interned value] pairs, always strings |
| 4 | List of [association type, target ID] text pairs |
| 5 | [revision, region input index, UTC timestamp, ordered relation member pairs] or [] for foundation |
| 6 | Absolute [lonE7, latE7] logical anchor or null |
| 7 | Boolean symbol owner flag |
| 8 | Geometry paths |
| 9 | True boundary line paths |
| 10 | Visibility rationale as text |

Paths are flat arrays `[kind, dx, dy, ...]`. Restart the accumulator at (0, 0) for every path. The first pair is absolute. Kind 0 contains one point. Kind 1 contains a line with at least two vertices. Kind 2 starts a new polygon and each subsequent kind 3 ring is a hole of that polygon. Rings repeat their first point. Longitude fits ±1,800,000,000 and latitude ±900,000,000. Within-tile deltas fit i32. Use 64-bit accumulators and check every addition.

Artificial polygon edges are for filling. Stroke field 9, computed by clipping the original boundary, to avoid drawing tile edges. The resolved LandArea carries the shared shoreline. The matching UnsurveyedArea carries no duplicate stroke. Thematic areas may overlap both surfaces. Related components share an assembly threshold. Read field 4 in both directions for feature links. Contact information is a forward link into the containing row's information map. A raw OSM member reference in field 5 is provenance and can refer to an object without its own semantic row.

## Validation and error handling

Reject unsupported major formats, schemas, catalog extension versions, invalid references, bad lengths, invalid grid locations and noncontiguous frames. Within extension version 1, skip unfamiliar `osea:` fields for display and preserve them for inspection. Catalog hashes cover the directory as well as compressed payloads. Verify the complete slice before trusting a new cache entry. Digests detect corruption and do not authenticate a publisher by themselves.

Defaults are 32 MiB per catalog, 128 MiB per tile, 16,384 entries, and 192 MiB of cumulative decoded data per read. The reader charges only frames selected by the query and decodes them one at a time. A caller can set a tighter bound with `Limits::totalBytes`. Compressed blocks, decoded thematic blocks and the Zstd window each have an 8 MiB limit. A decoded surface block can use 16 MiB for dense land and water boundaries. The reader decodes E7 paths directly into points. Each frame allows up to eight million signed integers in path arrays at positions 8 and 9. Metadata and array headers share a separate one-million-item budget. CBOR nesting must be below 32. Objects returned by a visitor and aggregate catalog reads are the caller's responsibility. Violations raise exceptions. Cancellation can occur after partial callbacks. Stage results when all-or-nothing application behavior is needed.

## Coastal catalogs

A catalog with `coastalPolicy` uses a shared source table. `sourceOrder[provenance[1]]` selects the key into `sourceInventory` for regional PBF features. The inventory includes the upstream replication date and digest. `tiles[].inputs` lists the regional data sources considered for a padded tile. `sources[region].inputKeys` is the union for the generation job. The separate offshore control retains its small `sources.offshore.inputs` list. `extractIndexSha256` identifies the source geometry index used in planning. A nonempty `pilot` is a partial build ineligible for publication.

Each job's preservation counts cover all its padded cells. A crossing feature can be counted in several cells. Count distinct logical IDs for chart-wide feature counts. The per-extract rejection counts in `sourceInventory` also include failures before geographic routing. In SCAMIN policy 2, crossing objects use their complete extent and class evidence independent of the worker-local neighbourhood. Other objects use local density including the processing margin. The coordinator verifies that adjacent tiles have identical classified edge intervals at each level.


### Progressive coastal updates

The stable catalog is an immediately usable snapshot. Only entries in `tiles` are installed. `progress` records the target plan digest, expected region count, pending region keys and whether the refresh has completed. Pending regions can still have older usable cells. Read availability from the tile list. A no-change refresh can leave the previous manifest in place. The workflow log records checks that involved no uploads.

A coastal region groups up to 72 cells with identical padded input dependencies. Coordinates and tile IDs remain independent of grouping. The ordered extract table stays fixed across regions. Resolve provenance through `sourceOrder` and look for the resulting key in `sources[region].revisions` first, then `sourceInventory`. This preserves older source revisions during a rolling update. Each committed region identifies its plan via `sources[region].planSha256`.

Each tile carries four `seams` hashes named W, E, S and N. Each hashes five ordered level/signature pairs. The signature hashes the concatenated normalized WKB of merged, collinear-simplified land and real shoreline intervals in E7 coordinates. Ignore isolated points of tangency. Compare the land on the west or south side by taking the symmetric difference with real shoreline intervals on the east or north tile. Both sides must independently record coincident real edges and show opposite surfaces there. In an all-water cell the water row carries any coincident real edges. A shared edge must agree with the adjacent published tile or its simultaneous replacement. Unmatched exterior edges remain available for the next batch. A raw worker subset tagged `regionalBatch` is never a publishable catalog.

## Regional transitions

Read the ordered source IDs in `sourceOrder`. A new inland coverage plan appends entries, keeping existing ordinals. For a retained region the fields `mapping`, `bindingIndex` and `scamin` under its source record override the catalogue defaults until replacement. Input metadata and hashes in its `revisions` object override the corresponding source inventory entry. The geographic plan has separate inland and coastal index hashes.
