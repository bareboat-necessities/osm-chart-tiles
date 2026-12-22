# OSEA 6 scale charts

Public catalogs use `tiles-<region>-catalog-v6/catalog.json` for `europe`, `australia` and `japan`. Australia and Japan require a v6 reader that recognizes their separate pack namespaces. Europe-only builds reject those catalogs. If rolling back the reader, deselect the Pacific catalogs first. Both `format` and `schema` must equal 6. The [band definitions](../README.md#what-is-available) specify exclusive lower display denominators in `above`. These community data are for evaluation only. All water is unsurveyed.

## Physical charts and views

A catalog row names one physical slice by `b<band>_<westE7>_<southE7>.osea`, aligned to the band grid. The row gives display reach, SHA-256, pack, offset, length and an array of thematic counts called `features`. Each immutable pack contains one physical group in one [15° square](#geographic-releases). In catalog order its slices must partition all bytes. The asset supplies the group, SHA-256, size and geographic URL.

| Physical group | Feature counts in order | Logical views |
|---|---|---|
| 1, 2 or 3 | One count | The corresponding broad band |
| 4 | Two counts | Approach and Harbor, with Harbor extending to the closest zoom |

`Catalog::open` exposes logical IDs numbered 1–5. The local views of a cell share one pack slice and one digest. An extracted file uses the logical ID as its filename. Use `Catalog::query` for display selection. A zero denominator selects the finest available view with SCAMIN disabled. The [model](model.md#dense-waterfronts) explains the building and road selections. Policy 2 records deleted context once per physical slice as `omittedContext`. An absent count means zero.

The grids exclude their north and east edges. Europe covers `[-45,15,75,75]`, Australia `[90,-60,180,0]` and Japan `[120,15,165,60]`. The reader requires coveragePolicy 3. The publisher records the working index hash in `sourceCatalogSHA256` and the interior quarter-degree inventory in `sourceRegions`. The first publication checks all 9,343 cells in the [frozen footprint](../config/coverage.json) from catalog SHA-256 `7f719d44f3e6b5c9e9a3fe56fe5bc4ab499746b00003ea72b60b94ce81df5fae`. Each key gives a quarter-degree latitude row, each pair an inclusive range of quarter-degree longitude columns. Later publications check the current inventory and require identical counts and display bounds for unchanged inputs. The private source index remains separate.

## Public header and directory

The 28-byte little-endian header `<4sHH4iI` contains OSEA, version 6, a bit mask with bit `band−1` for each supplied view and bit 8 for shared surface references, west/south/east/north bounds in E7 and the directory count. Each 48-byte entry uses `<BBHI4iIIIIII`. The first entry is the surface. Subsequent entries group at most 64 thematic records. The union of all views stores each block once.

| Byte | Field |
|---|---|
| 0, 1, 2 | Kind (surface 0 or thematic 1), view mask, uint16 row count |
| 4 | SCAMIN for passage visibility, zero for surfaces |
| 8 | Four signed E7 display bounds including symbol reach |
| 24, 28, 32 | Byte offset within the slice, compressed and decoded block sizes |
| 36, 40 | Compressed and decoded sizes of the core stream |
| 44 | Original local SCAMIN, otherwise the effective SCAMIN for broad charts |

Every block contains two independent checksummed Zstandard streams. Both carry a definite-length CBOR root and their own local string pool. The core is `[6, strings, rows, approachMask]`. Supplementary inspection data are `[6, strings, rows]`. Both streams have the same row count and order. A caller can skip whole blocks using view, bounds, scale or section filters. Setting `Query::inspection` to false skips the second stream. Full verification reads both.

The [vocabulary](../include/osea/vocabulary.hpp) assigns explicit unsigned IDs per domain. IDs are append-only. Encode a known symbol as a positive CBOR integer. For an unlisted spelling use `[0, index]` where the index identifies a string in this frame, starting at zero. Bare zero, invalid indices, unknown positive IDs, duplicate keys after expansion and duplicate numeric assignments are errors. The wire encoding is independent of the C++ enum layout. CBOR uses the shortest available unsigned integer encoding.

The standalone reader exports the [producer and product identities](../include/osea/identity.hpp) and the vocabulary domains. `Feature::classCode` and `Association::code` carry the typed IDs alongside the original text. Known spellings in a literal escape resolve to the same IDs. Future spellings remain `Literal` with their exact text. Consumers can use `vocabulary::spelling` for attribute and source keys. Catalog IDs are separate from wire codes.

| Row position | Meaning |
|---|---|
| 0 | Feature identity as described below |
| 1 | Class symbol |
| 2 | Flat alternating attribute symbols and typed values. Nested keys stay literal. Absent keys and explicit nulls are distinct. |
| 3 | Flat alternating source symbols and coded values. OSM values retain their original spelling and script. |
| 4 | Flat alternating association symbols and target IDs, preserving order |
| 5–6 | E7 anchor pair or null, followed by the ownership boolean |
| 7–8 | Geometry and real shoreline byte strings |

The core contains names, translations and seamark tags. Inspection rows are pairs of supplementary tags and UTC Unix seconds (unsigned integer or null). SCAMIN stays in the directory. No visibility explanation is stored.

Feature and association identities with an OSM prefix use `[4 × id + kind, suffixIndex]`. Kind 0 means node, 1 means way and 2 means relation. The suffix includes the slash before the class. Other identities use text. Revision numbers, input ordinals and relation membership stay in private working data.

Each tag value is either a positive integer in the key's domain in `valueDomains()` or a negative integer equal to −1 minus its string pool index. Append values in order. The reader rejects invalid codes and preserves exact spelling for uncoded values, including names in any script. Duplicate keys after expansion are invalid.

Geometry uses unsigned LEB128. Each byte string starts with a path count. Each path begins with `4 × point count + kind`, using the kinds described below. Start each path at (0, 0). An even command gives twice the ZigZag longitude delta, followed by the ZigZag latitude delta. Append the resulting E7 point to the frame's literal table. An odd command gives twice a zero-based literal index plus one. The next integer is twice a run length plus a reverse bit. Copy at least two existing literals in that direction. Codes 0 and 1 instead select the tile's surface literal table in forward or reverse order, followed by the run length. These references are valid only in thematic blocks with header bit 8 set. Feature-only reads then decode the surface core once using the original coordinates before Approach filtering. No neighboring tile or other scale file is needed. Only literal points enter the table. The final copied coordinate becomes the next delta origin. Counts, closure, coordinate ranges, references and exact end positions are checked.

A nonempty surface mask contains one bit per original vertex, least significant bit first, in row order with geometry before real edges. A point path must retain its single vertex. Lines must retain both endpoints and polygon rings at least four vertices including the closing point. Verification checks the mask and the bounds of the original geometry before any simplification. Approach retains the marked vertices. Harbor uses the exact original E7 paths. The generator simplifies land and water together, protects endpoints and seams, and checks ring validity, internal edge cancellation and total area. An empty mask means every view uses the full surface. The producer round-trips the ordered full records before compression and verifies every view with the standalone reader before publishing the catalog last.

## Regional working format

The OCT project uses **.osea** for a geographic tile and **.pack** for a transport file. All binary header integers are little endian. Coordinates are signed WGS84 longitude and latitude in units of 10⁻⁷ degrees, also called E7. The schema version is 1. No serialized C++ layout, platform pointer, dictionary or renderer state is required.

### Coverage and addressing

Grid edges are multiples of 2,500,000 E7. West and south are inclusive. North and east are exclusive for point ownership. When rounding a computed anchor would move it across the east or north edge, the encoder clamps it to the final E7 coordinate of its original cell for all fragments. Both fragments of a cut path retain the shared endpoint. A line on an edge belongs to the northern or eastern tile. The logical name is `<westE7>_<southE7>.osea`. Regional samples are inside Europe. Wrapping and polar caps are outside the profile. Query bounds use closed intersection to find potential display hits.

The UTF-8 JSON catalog includes format, schema, extensions, mapping and scamin versions, grid spacing, generation, attribution, sources, basemap components, optional ETOPO, compression, availability, tiles and assets. A generation is the SHA-256 of the canonical sorted compact JSON without the generation key, with UTF-8 characters and one LF. The hosted generator records its commit in `generatorRevision`. A local run without GITHUB_SHA writes null. Each immutable asset name starts with its lowercase SHA-256. The stable entry contains the same bytes as the immutable catalog. The pack is a concatenation of exact tile bytes. The external index is the catalog. Each tile record includes a pack filename, URL, byte offset relative to the start of the pack, length, SHA-256 of that slice, name, bounds, display bounds and region. Read the half-open byte interval [offset, offset + length). No archive decompression is needed for other cells.

`available` indicates a built window. `empty-nautical` has a verified surface with zero nautical rows. `unbuilt` denotes regions deliberately omitted from the run. `unavailable` is the default outside configured samples. Failed regions produce an error report and cannot replace earlier verified cells. A pending region without earlier tiles is unavailable. None of these states certifies clear water.

### Geographic releases

The public scale catalog lists a release for every chart pack. For a tile with southwest corner `(west, south)`, use `15 * floor(south / 15)` and `15 * floor(west / 15)` for the area origin. Format latitude then longitude as unsigned whole degrees preceded by `n` or `s`, then `e` or `w`. Zero uses `n0` and `e0`. For example, longitude −0.25° and latitude 50° give `tiles-europe-v6-n45-w15`. Use `tiles-australia-v6-s45-e150` for Sydney and `tiles-japan-v6-n30-e135` for Tokyo. Each quarter-degree cell belongs to exactly one area. Display reach and worker grouping do not affect placement.

The generator reads its separate working index from `tiles-europe-build-v6/catalog.json`. Source packs use 15° longitude strips. Both the working tile and its asset specify `https://github.com/bareboat-necessities/osm-chart-tiles/releases/download/tiles-europe-build-v6-<longitude>/<sha256>.pack`. The example above uses `tiles-europe-build-v6-w15`. Writers target 32 MiB per pack, allowing a single larger tile up to 96 MiB. Source snapshots and preservation reports share the build index release. Installed files share a flat directory keyed by digest.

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

Ordered frames follow without gaps or trailing bytes. Each is a single Zstandard frame with a declared content size and checksum. Entries 0 through 4 use Low, Medium, High, Full and Full. Both detailed entries carry the same corrected source. Public Approach and Harbor share a frame. For denominators from 10,000,000, 1,500,000, 350,000, 90,000 and below 90,000, select the corresponding level. Thematic rows are sorted by descending scaleMinimum, anchor and ID. This separates overview surfaces and lets queries skip hidden blocks. Feature geometry has one resolution. The directory is a flat spatial index, and feature IDs are filtered after decompressing candidate blocks.

## Working frame payload

Use definite-length canonical CBOR. Integers are mathematical values using standard CBOR byte order. A payload is the array `[strings, rows]`. Interned strings are zero-based references into this block alone. Every row has 11 positions.

| Position | Value |
|---|---|
| 0 | Stable semantic ID as text, formed from n, w or r plus OSM ID, feature class and optional light component. Surface IDs use tile ID and class |
| 1 | Interned class code |
| 2 | Typed attribute map. Complex values are maps, repeated values are arrays, null is explicit unknown, absent keys remain absent |
| 3 | Source dictionary of [interned key, interned value] pairs, always strings |
| 4 | List of [association type, target ID] text pairs |
| 5 | [revision, region input index, UTC Unix seconds or null, ordered relation member pairs] or [] for foundation |
| 6 | Absolute [lonE7, latE7] logical anchor or null |
| 7 | Boolean symbol owner flag |
| 8 | Geometry paths |
| 9 | True boundary line paths |
| 10 | Boolean flag for ordinary waterfront context |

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

## Independent depth data

A physical tile may carry a depth object with bytes, sha256 and the source
and datum of a single origin. For a partitioned tile the sources object
maps each contributing dataset ID to its native datum. Exactly one of those
representations applies according to cardinality. The blocks retain individual
headers and may never span a datum boundary. Each tile references one
immutable SHA-256.depth.pack alongside its geographic pack. The existing OH6
wire codec is unchanged. Band 4 shares its pack with the Harbor view.
The generated reader rules limit each modeled source by region, digest,
datum and band. Modeled companions are limited to 4 MiB per physical tile
at catalog admission and verification. Survey packs retain the 128 MiB limit.
Catalog hydrography records include processingSha256 and
the reviewed source digest, separately from the OSM slice digest.
