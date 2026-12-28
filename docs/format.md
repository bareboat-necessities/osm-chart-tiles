# OSEA 7 scale charts

Readers, tools and depth blocks accept format 7 only. Earlier formats are not supported. These community data are for evaluation only. All water is unsurveyed.

The files below are little endian. Coordinates are signed WGS84 longitude and latitude in 1e-7 degree, called E7. The [test vectors](../tests/vectors/README.md) hold small charts with their decoded rows. The [C++ reader](../include/osea/reader.hpp) and the [TypeScript reader](../typescript/src/osea.ts) both decode them.

| File | Contents |
|---|---|
| `charts.json.zst` | Client catalog of one market |
| `<sha256>.pack` | Slices of one scale group in one 15° square |
| `<sha256>.depth` | Depth companions of one 15° square |
| `<sha256>.names` | Search index part for one 15° square |
| `<sha256>.waterways` | Waterway graph of one 15° square |

## Catalog

`charts.json.zst` in `tiles-<market>-catalog-v7` is the entry point for `europe`, `australia` and `japan`. The same release keeps recent versions as `<sha256>.charts.json.zst`. The file is one Zstandard frame of JSON. `format` and `schema` equal 7. The [band definitions](../README.md#what-is-available) give exclusive lower display denominators in `above`.

| Field | Meaning |
|---|---|
| `releases.charts` | Start of the address of every file, up to the square |
| `releases.catalog` | Address of the catalog release |
| `assets` | Files by name with `sha256`, `bytes`, `square` and either `band` for a chart pack or `kind` for `names`, `waterways` and `depth` |
| `tiles` | One row for each slice |
| `hydrography` | Header of each depth source by ID. A header can repeat the ID in `dataset`, and the two must then agree |
| `attribution`, `generation`, `targetFC` | Credits, identity of the build and the feature catalogue it follows |
| `progress` | `{"complete": false}` while a rebuild still has regions to publish, otherwise absent. The listed charts are usable in both cases |

The address of a file is `releases.charts`, `square`, `/` and the file name. A tile row holds `id`, `pack`, `length`, `sha256`, `features` and, where they apply, `display` and `depth`. Slices lie back to back in row order, so the offset of a slice is the sum of the lengths before it in the same pack. `display` is present only when symbols reach past the bounds that the ID implies. `depth` holds `pack`, `offset`, `bytes`, `sha256` and `sources`, a list of `hydrography` IDs.

A reader ignores fields and asset kinds it does not know. The generator keeps its own complete record as `catalog.json` beside this file. It holds the evidence for the build and is not meant for clients.

### Signature

A catalog can end with a Zstandard skippable frame that signs all bytes before it. Decoders skip the frame, so a reader that does not check signatures needs no change.

| Offset | Bytes | Field |
|---|---|---|
| 0 | 4 | `5e 2a 4d 18`, a skippable frame |
| 4 | 4 | Length 104 |
| 8 | 8 | `OSEA`, then 1 as u32 |
| 16 | 32 | Ed25519 public key |
| 48 | 64 | Ed25519 signature |

The catalog names the digest of every slice, index and depth companion, so its signature covers all of them. A client compares the public key with the keys it trusts before it uses the catalog. [`osea/signature.hpp`](../include/osea/signature.hpp) does this with OpenSSL. The publisher signs when the repository has the secret `OSEA_SIGNING_KEY`.

### Geographic releases

For a tile with southwest corner `(west, south)`, use `15 * floor(south / 15)` and `15 * floor(west / 15)` for the square. Write latitude, then longitude, as unsigned whole degrees after `n` or `s`, then `e` or `w`. Zero uses `n0` and `e0`. Longitude −0.25° and latitude 50° give the release `tiles-europe-v7-n45-w15`. Sydney is in `tiles-australia-v7-s45-e150` and Tokyo in `tiles-japan-v7-n30-e135`. Each cell belongs to one square. Display reach does not change this.

## Slices

A slice is named `b<band>_<westE7>_<southE7>.osea` and aligned to the band grid. The grids exclude their north and east edges.

| Scale group | Counts in `features` | Views |
|---|---|---|
| 1, 2 or 3 | One | Overview, General or Coastal |
| 4 | Two | Approach and Harbor. Harbor extends to the closest zoom |

### Header

| Offset | Type | Field |
|---|---|---|
| 0 | 4 bytes | ASCII `OSEA` |
| 4 | u16 | Version 7 |
| 6 | u16 | Bit `band − 1` for each view, and bit 8 when objects refer to the shoreline of the surface |
| 8 | 4 × i32 | West, south, east, north |
| 24 | u32 | Number of blocks |
| 28 | u32 | Compressed directory size |
| 32 | u32 | Directory size |

The compressed directory follows the header, then the blocks without gaps. Every compressed part of a slice is one Zstandard frame with a content size and checksum, made with the shared [32 KB dictionary](../schema/dictionary.zdict). The frame carries no dictionary ID, because the format allows only this one.

### Directory

The directory is a sequence of varints, one column after the other. A varint is unsigned LEB128 in its shortest form. Signed numbers use ZigZag: 0, −1, 1, −2 become 0, 1, 2, 3.

| Column | Value for each block |
|---|---|
| 1 | Number of objects |
| 2 | Scale minimum for passage, zero for the surface |
| 3 | Scale minimum minus the local scale minimum |
| 4 | Mask of the layers in the block |
| 5–8 | West, south, east and north of the display extent, each as a signed difference from the same side of the header |
| 9–10 | Compressed and decoded size of the core frame |
| 11–12 | Compressed and decoded size of the inspection frame |

Block 0 is the surface with land and water. Every other block holds at most 64 objects with one scale minimum. A reader skips blocks by scale, extent, layer and view. Approach leaves out blocks whose scale minimum is 65,000 or less. In both detail views a block shows at its local scale minimum when that reaches the lower limit of the next broader band, and otherwise at its scale minimum.

The core frame draws and names the objects. The inspection frame adds the remaining source tags and the date of each object. A renderer never needs it.

### Layers

| Bit | Layer | Bit | Layer |
|---|---|---|---|
| 0 | other | 8 | recreation |
| 1 | aids | 9 | live |
| 2 | hazards | 10 | water |
| 3 | rules | 11 | land |
| 4 | routes | 12 | seabed |
| 5 | structures | 13 | limits |
| 6 | services | 14 | names |
| 7 | safety | 15 | surface |

Every class belongs to one layer in the [vocabulary](../schema/vocabulary.json). Blocks never mix a surface with objects. They can mix other layers, so a reader also filters objects.

## Frames

A frame is a list of columns. Each starts with `id * 2 + critical` and its length in bytes, both varints. IDs ascend. Empty columns are left out. A reader skips an unknown column when the critical bit is clear and rejects the frame when it is set. All columns below are critical.

| ID | Column | Contents |
|---|---|---|
| 1 | Strings | Length and UTF-8 bytes of each string of this frame |
| 2 | Identities | One head for each object |
| 3 | Numbers | OSM number as a signed difference from the previous object of the same kind |
| 4 | Classes | Class symbol |
| 5 | Flags | Bit 0 when this fragment draws the symbol, plus twice the anchor form |
| 6 | Anchors | Longitude and latitude for anchor form 2 |
| 7 | Attribute counts | Number of attributes |
| 8 | Attribute keys | Attribute symbols |
| 9 | Attribute values | Typed values |
| 10 | Tag counts | Number of source tags |
| 11 | Tag keys | Source symbols |
| 12 | Tag values | Coded or spelled values |
| 13 | Links | Number of links, then each link |
| 14 | Path heads | Number of paths and the head of each, first for the geometry, then for the real edges |
| 15 | Runs | Repeated vertices |
| 16, 17 | Longitude and latitude steps | One byte for each new vertex |
| 18 | Step bits | Low bits of the steps |
| 19 | Keep mask | Shoreline vertices that Approach keeps |
| 20 | Times | Zero for no date, otherwise 1 plus the signed difference in Unix seconds |

The inspection frame uses columns 1, 10, 11, 12 and 20. An object lists all its values together, so columns read in step with the objects.

**Symbols.** The vocabulary numbers every known class, attribute, association and source key. The number is written as it is. Zero announces a name outside the vocabulary, and the index of its string follows. A reader that meets a number above its own table skips an attribute, a tag or a link. It delivers an object as `osea:Unknown-<number>`, since it can be a hazard.

**Identities.** The head is `form * 4 + kind`. Kinds 0, 1 and 2 are an OSM node, way and relation, and column 3 holds the number. Form 0 ends the ID with `/` and the class, form 1 ends it after the number, and a higher form adds string `form − 2`. Kind 3 is the string `form` alone.

**Links.** A link is an association symbol and a target. The target is an object of the same block as its row number plus 1, or 0, an identity head and the difference from the number of the object itself.

**Values.** The low three bits of the first varint give the type. The rest is `n`.

| Type | Value |
|---|---|
| 0, 1 | The integer `n`, or `−1 − n` |
| 2 | String `n` |
| 3 | `n` values |
| 4 | `n` pairs of an attribute symbol and a value |
| 5 | False, true or null for `n` = 0, 1 or 2 |
| 6 | An IEEE 754 double in the next eight bytes |
| 7 | A signed varint divided by `10^n` |

The scale minimum of an object comes from its block and is not repeated. A tag value is `index * 2 + 1` for a string, or `code * 2` for a value that the vocabulary lists under its key.

**Paths.** The head is `vertices * 8 + exact * 4 + kind`. Kind 0 is a point, 1 a line, 2 the outer ring of a polygon and 3 a hole of the ring before it. A ring leaves out its closing vertex. New vertices lie on a grid of 1000, 250, 100, 10 and 10 E7 units for bands 1 to 5. Points and anchors always use 10 units, which is 0.11 m. A path with the exact bit uses 1 unit.

A line or ring alternates between new and repeated vertices. The first varint in column 15 says how many vertices remain after the new ones. If it is zero, the path is complete. Otherwise the next varint is `run * 4 + shared * 2 + reverse`, followed by the signed difference between the start of the run and the vertex after the previous run of the same kind. A run copies vertices from the new vertices of this frame or, with the shared bit, from those of the surface frame. This repeats until the path is complete. A run never refers to a run.

A new vertex is a step from the last vertex in grid cells. Round a value to its cell with `floor((value + floor(grid / 2)) / grid)`. The first step of a frame starts at the southwest corner of the slice. The step is one byte for each axis. Below 16 the byte is the ZigZag number itself. Otherwise the number has `byte / 8 − 1` low bits in column 18, and `8 + byte % 8` above them. Column 18 is filled from its lowest bit, longitude before latitude.

**Keep mask.** The mask has one bit for each original vertex of the surface, lowest bit first, geometry before real edges. Approach keeps the marked vertices. Harbor uses all. An empty mask keeps everything.

**Anchors.** Form 0 has no anchor, form 1 uses the first vertex, and form 2 adds signed steps of 10 units to the first vertex, which is first rounded to that grid like a path vertex.

## Vocabulary

[`schema/vocabulary.json`](../schema/vocabulary.json) is the source of all numbers. [`tools/vocabulary.py`](../tools/vocabulary.py) writes the tables for C++ and TypeScript, and CI checks that they agree. Numbers are only ever added. The dictionary is fixed for format 7.

## Indexes

Dense squares can have multiple `.names` assets. Load every matching asset with the same name index. Each file has its own string pool and starts its coordinate deltas at the square origin. The generator removes duplicate hits across the whole square before writing the parts.

Both indexes start with a 20-byte header: ASCII `OSEI`, version 7 as u16, kind as u16, the west and south of the square as i32 and the decoded size as u32. One Zstandard frame without the dictionary follows. It holds columns as above, with these IDs. Positions are signed steps of 10 units.

| ID | Names, kind 1 | Waterways, kind 2 |
|---|---|---|
| 1 | Strings | Strings |
| 2 | Number of names of each place | Junction longitudes |
| 3 | String of each name, as a signed step from the one after the last | Junction latitudes |
| 4 | Class symbol | Rows of a class symbol, name index plus 1, flags and four limits |
| 5 | Longitudes | First junction of each edge, as a signed step |
| 6 | Latitudes | Second junction, as a signed step from the first |
| 7 | Smallest scale that shows the place | Row in column 4 |
| 8 | OSM kind, or 3 for none | Number of vertices between the junctions |
| 9 | OSM number, as a signed step for each kind | Longitudes of these vertices |
| 10 | | Latitudes |

Limits are the largest draught, beam, height and length in centimetres, or zero when OpenStreetMap has none. Flag 1 is a lock and flag 2 a way that is disused or closed to boats. A route over these graphs is a planning aid. It knows nothing about depth, traffic or closures.

## Validation and error handling

Reject other versions, invalid references, bad lengths, counts that do not match and data left over in any column. Check the digest of a slice before it enters a cache. Digests find damage, and only the signature says who made the file.

The C++ reader allows 32 MiB for a catalog, 128 MiB for a slice, 16,384 blocks and 192 MiB of decoded data in one read. A block may decode to 8 MiB and the surface to 16 MiB. The Zstandard window is limited to 8 MiB, a frame to 4 million vertices and one million other items. `Limits` sets tighter bounds. Violations raise exceptions. Cancellation can happen after some callbacks, so collect results first when they have to apply together.

## Depth companions

A detail cell can refer to depth areas and contours. Several cells of one square share a `.depth` file of at most 32 MiB, and a client downloads only the interval it needs. The blocks use the [OH7 codec](../include/osea/hydro.hpp). Each keeps the header of its source and never crosses a datum boundary. Approach and Harbor share a companion. Modeled companions are limited to 4 MiB for each cell and [checked against the depth policy](../tools/check-depth.py) before publication. The reader has no table of sources, so a new source needs no new reader.

## Publishing

The public grid covers `[-45,15,75,75]` for Europe, `[90,-60,180,0]` for Australia and `[120,15,165,60]` for Japan. The reader requires coveragePolicy 3. `catalog.json` records the working index hash in `sourceCatalogSHA256` and the interior quarter-degree inventory in `sourceRegions`. The first publication checks all 9,343 cells in the [frozen footprint](../config/coverage.json) from catalog SHA-256 `7f719d44f3e6b5c9e9a3fe56fe5bc4ab499746b00003ea72b60b94ce81df5fae`. Each key gives a quarter-degree latitude row, each pair an inclusive range of quarter-degree longitude columns. Later publications check the current inventory and require identical counts and display bounds for unchanged inputs.

The generator simplifies land and water together, protects endpoints and seams, and checks ring validity, internal edge cancellation and total area on the vertex grid. If a surface fails on the grid, it stays exact. The generator decodes every slice with the public reader and compares all rows before it publishes the catalog last.

The working format below is private to the generator and has its own version number.

## Regional working format

The OCT project uses **.osea** for a geographic tile and **.pack** for a transport file. All binary header integers are little endian. Coordinates are signed WGS84 longitude and latitude in units of 10⁻⁷ degrees, also called E7. The schema version is 1. No serialized C++ layout, platform pointer, dictionary or renderer state is required.

### Coverage and addressing

Grid edges are multiples of 2,500,000 E7. West and south are inclusive. North and east are exclusive for point ownership. When rounding a computed anchor would move it across the east or north edge, the encoder clamps it to the final E7 coordinate of its original cell for all fragments. Both fragments of a cut path retain the shared endpoint. A line on an edge belongs to the northern or eastern tile. The logical name is `<westE7>_<southE7>.osea`. Regional samples are inside Europe. Wrapping and polar caps are outside the profile. Query bounds use closed intersection to find potential display hits.

The UTF-8 JSON catalog includes format, schema, extensions, mapping and scamin versions, grid spacing, generation, attribution, sources, basemap components, optional ETOPO, compression, availability, tiles and assets. A generation is the SHA-256 of the canonical sorted compact JSON without the generation key, with UTF-8 characters and one LF. The hosted generator records its commit in `generatorRevision`. A local run without GITHUB_SHA writes null. Each immutable asset name starts with its lowercase SHA-256. The stable entry contains the same bytes as the immutable catalog. The pack is a concatenation of exact tile bytes. The external index is the catalog. Each tile record includes a pack filename, URL, byte offset relative to the start of the pack, length, SHA-256 of that slice, name, bounds, display bounds and region. Read the half-open byte interval [offset, offset + length). No archive decompression is needed for other cells.

`available` indicates a built window. `empty-nautical` has a verified surface with zero nautical rows. `unbuilt` denotes regions deliberately omitted from the run. `unavailable` is the default outside configured samples. Failed regions produce an error report and cannot replace earlier verified cells. A pending region without earlier tiles is unavailable. None of these states certifies clear water.

### Working releases

The generator reads its separate working index from `tiles-europe-build-v7/catalog.json`. Source packs use 15° longitude strips. Both the working tile and its asset specify `https://github.com/bareboat-necessities/osm-chart-tiles/releases/download/tiles-europe-build-v7-<longitude>/<sha256>.pack`. The example above uses `tiles-europe-build-v7-w15`. Writers target 32 MiB per pack, allowing a single larger tile up to 96 MiB. Source snapshots and preservation reports share the build index release. Installed files share a flat directory keyed by digest.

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
