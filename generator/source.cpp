// Copyright (c) 2026 Mikhail Grushinskiy
#include "source.hpp"
#include "../src/columns.hpp"
namespace osea::source {
namespace {
// Limit definite-length CBOR nesting and item count before building the DOM.
struct Cursor {
  const Bytes &b;
  size_t pos = 0, budget = 1000000, coordinates = 8000000;
  std::pair<unsigned, uint64_t> header(bool binary = false) {
    require(pos < b.size(), "short CBOR");
    unsigned h = b[pos++], kind = h >> 5, ad = h & 31;
    require(ad < 28 && kind != 6 && (binary || kind != 2), "unsupported CBOR");
    uint64_t count = ad;
    if (ad >= 24) {
      unsigned len = 1u << (ad - 24);
      require(len <= b.size() - pos, "short CBOR integer");
      count = 0;
      while (len--)
        count = count * 256 + b[pos++];
    }
    return {kind, count};
  }
  uint64_t array() {
    require(budget, "CBOR resource limit");
    --budget;
    auto [kind, count] = header();
    require(kind == 4 && count <= b.size() - pos, "bad CBOR array");
    return count;
  }
  int64_t delta() {
    auto [kind, n] = header();
    require(kind <= 1 && n <= INT32_MAX, "invalid path integer");
    return kind ? -1 - int64_t(n) : int64_t(n);
  }
  void skip(unsigned depth) {
    require(depth < 32 && budget, "CBOR resource limit");
    --budget;
    auto [kind, count] = header();
    if (kind == 3) {
      require(count <= b.size() - pos, "bad CBOR text");
      pos += count;
    }
    if (kind == 4 || kind == 5) {
      require(count <= budget, "CBOR container limit");
      for (uint64_t i = 0; i < count; i++) {
        skip(depth + 1);
        if (kind == 5)
          skip(depth + 1);
      }
    }
  }
};
template <class Decode>
Stats readFrames(Decode decode, unsigned version, unsigned surfaces,
                 unsigned level, const Tile &t, const Query &q, Visitor visit,
                 Limits limits, std::stop_token cancel) {
  poll(cancel);
  require(valid(q.bounds) && level < surfaces, "invalid query");
  Input in(t, limits);
  auto h = in.get(0, 28);
  require(std::equal(h.begin(), h.begin() + 4, "OSEA") &&
              le(&h[4], 2) == version && le(&h[6], 2) == (t.band ? t.band : 1),
          "unsupported OSEA tile or schema");
  auto tileBox = bbox(&h[8]);
  if (!t.id.empty())
    require(t.bounds == tileBox, "catalog tile mismatch");
  auto n = le(&h[24]);
  require(n >= surfaces && n <= limits.maxBlocks, "block count exceeds bounds");
  require(q.passageScales.empty() || q.passageScales.size() == n - surfaces,
          "passage index size mismatch");
  auto dir = in.get(28, 36ull * n);
  std::unique_ptr<ZSTD_DCtx, decltype(&ZSTD_freeDCtx)> ctx(ZSTD_createDCtx(),
                                                           ZSTD_freeDCtx);
  require(ctx && !ZSTD_isError(ZSTD_DCtx_setParameter(
                     ctx.get(), ZSTD_d_windowLogMax, limits.windowLog)),
          "invalid decoder limits");
  Stats stats;
  uint64_t thematic = 0;
  uint64_t expected = 28 + dir.size();
  for (unsigned i = 0; i < n; i++) {
    poll(cancel);
    auto p = &dir[36ull * i];
    unsigned kind = p[0], lod = p[1], count = le(p + 2, 2), scale = le(p + 4),
             off = le(p + 24), len = le(p + 28), raw = le(p + 32);
    auto bounds = bbox(p + 8);
    require((i < surfaces
                 ? (kind == 0 && lod == i && scale == 0 && count <= 2)
                 : (kind == 1 && lod == 0 && scale && count <= 64 &&
                    (!t.band || scale > bands.at(t.band - 1).floor))) &&
                count,
            "bad block directory");
    require(off == expected && len && raw && len <= limits.blockBytes &&
                raw <= (kind ? limits.blockBytes : limits.surfaceBytes) &&
                expected + len <= in.size,
            "invalid block extent");
    expected += len;
    if (kind)
      thematic += count;
    auto visible = kind && !q.passageScales.empty()
                       ? q.passageScales[i - surfaces] : scale;
    if (!intersects(bounds, q.bounds) ||
        (kind == 0 ? (!q.surfaces || lod != level)
                   : (!q.features || q.scale > visible)))
      continue;
    require(raw <= limits.totalBytes - stats.decoded,
            "decompression budget exceeded");
    auto bytes = inflate(in, ctx.get(), off, len, raw, cancel);
    stats.blocks++;
    stats.compressed += len;
    stats.decoded += raw;
    std::vector<Feature> features(count);
    decode(bytes, features, kind, scale, cancel, limits);
    for (auto &f : features) {
      if (!q.id.empty() && q.id != f.id)
        continue;
      require(!f.geometry.empty(), "empty geometry");
      if (!intersects(featureBounds(f, tileBox), q.bounds))
        continue;
      stats.features++;
      visit(std::move(f));
    }
  }
  require(!t.featureCount || *t.featureCount == thematic,
          "chart feature count mismatch");
  require(expected == in.size, "inconsistent tile length");
  return stats;
}
int64_t integer(const Json &v) {
  require(v.is_number_integer(), "integer required");
  if (v.is_number_unsigned())
    require(v.get<uint64_t>() <= UINT32_MAX, "integer too large");
  auto x = v.get<int64_t>();
  require(x >= INT32_MIN && x <= INT32_MAX, "integer overflow");
  return x;
}
// Land, water and shoreline repeat the same E7 coordinates. Read their
// flat arrays straight into native points so the JSON DOM holds only metadata.
std::vector<Path> parsePaths(Cursor &cursor, bool edges,
                             std::stop_token cancel) {
  auto paths = cursor.array();
  require(paths <= cursor.budget, "too many paths");
  std::vector<Path> result;
  bool exterior = false;
  for (uint64_t n = 0; n < paths; ++n) {
    auto size = cursor.array();
    require(size >= 3 && size % 2 == 1 && size <= cursor.coordinates,
            "malformed or excessive path");
    cursor.coordinates -= size;
    auto k = cursor.delta();
    require(k >= 0 && k <= 3 && (!edges || k == 1) && (k != 3 || exterior),
            "bad geometry type");
    exterior = k >= 2;
    Path path{Path::Kind(k), {}};
    int64_t x = 0, y = 0;
    path.points.reserve(size / 2);
    for (size_t i = 1; i < size; i += 2) {
      if ((i & 8191) == 1)
        poll(cancel);
      x += cursor.delta();
      y += cursor.delta();
      path.points.push_back(point(x, y));
    }
    auto &v = path.points;
    require((k == 0 && v.size() == 1) || (k == 1 && v.size() >= 2) ||
                (k >= 2 && v.size() >= 4 && v.front().lonE7 == v.back().lonE7 &&
                 v.front().latE7 == v.back().latE7),
            "invalid path size or closure");
    result.push_back(std::move(path));
  }
  return result;
}
// Copy the CBOR metadata in runs. Replace each pair of path arrays with
// nulls so row indices stay fixed. Validate every length before allocation.
Json decodeFrame(const Bytes &bytes, std::vector<Feature> &features,
                 std::stop_token cancel) {
  Cursor cursor{bytes};
  require(cursor.array() == 2, "bad frame");
  cursor.skip(1); // string pool
  require(cursor.array() == features.size(), "row count mismatch");
  Bytes metadata;
  size_t start = 0;
  for (auto &f : features) {
    require(cursor.array() == 11, "bad row");
    for (unsigned field = 0; field < 8; ++field)
      cursor.skip(3);
    metadata.insert(metadata.end(), bytes.begin() + start,
                    bytes.begin() + cursor.pos);
    f.geometry = parsePaths(cursor, false, cancel);
    f.realEdges = parsePaths(cursor, true, cancel);
    metadata.insert(metadata.end(), 2, 0xf6);
    start = cursor.pos;
    cursor.skip(3); // ordinary waterfront flag
  }
  require(cursor.pos == bytes.size(), "trailing CBOR");
  metadata.insert(metadata.end(), bytes.begin() + start, bytes.end());
  return Json::from_cbor(metadata);
}
void workingRows(const Json &doc, std::vector<Feature> &features, unsigned kind,
                 unsigned scale, std::stop_token cancel) {
  const auto count = features.size();
  auto &pool = doc.at(0);
  auto &rows = doc.at(1);
  require(pool.is_array() && rows.is_array() && rows.size() == count,
          "row count mismatch");
  auto str = [&](const Json &idx) {
    return pool.at(size_t(integer(idx))).get<std::string>();
  };
  for (size_t j = 0; j < rows.size(); ++j) {
    poll(cancel);
    auto &row = rows.at(j);
    auto &f = features[j];
    f.id = row.at(0);
    f.type = str(row.at(1));
    f.classCode = vocabulary::lookup<vocabulary::classNames>(f.type);
    f.attributes = row.at(2);
    f.source = Json::object();
    require(f.attributes.is_object() &&
                (!kind || f.attributes.at("scaleMinimum") == scale),
            "scale mismatch");
    for (auto &kv : row.at(3))
      require(f.source.emplace(str(kv.at(0)), str(kv.at(1))).second,
              "duplicate source");
    for (auto &a : row.at(4)) {
      auto &link = f.associations.emplace_back(Association{a.at(0), a.at(1)});
      link.code = vocabulary::lookup<vocabulary::associationNames>(link.type);
    }
    f.provenance = row.at(5);
    const auto &anchor = row.at(6);
    if (!anchor.is_null())
      f.anchor = point(integer(anchor.at(0)), integer(anchor.at(1)));
    f.ownsSymbol = row.at(7);
  }
}
void decodeWorking(const Bytes &bytes, std::vector<Feature> &features,
                   unsigned kind, unsigned scale, std::stop_token cancel,
                   Limits) {
  auto doc = decodeFrame(bytes, features, cancel);
  workingRows(doc, features, kind, scale, cancel);
}
bool expectedTile(const Tile &t) {
  const auto &b = t.bounds;
  auto w = std::llround(b[0] * 1e7), s = std::llround(b[1] * 1e7);
  return w % 2500000 == 0 && s % 2500000 == 0 && b[0] == w / 1e7 &&
         b[1] == s / 1e7 && b[2] == b[0] + 0.25 && b[3] == b[1] + 0.25 &&
         t.id == std::to_string(w) + "_" + std::to_string(s) + ".osea";
}
unsigned detail(unsigned s) {
  return s >= 10000000  ? 0
         : s >= 1500000 ? 1
         : s >= 350000  ? 2
         : s >= 90000   ? 3
                        : 4;
}
} // namespace
Catalog Catalog::open(const std::filesystem::path &path, Limits limits) {
  require(std::filesystem::file_size(path) <= limits.catalogBytes,
          "catalog limit");
  std::ifstream f(path);
  require(f.good(), "cannot read catalog");
  auto j = Json::parse(f, [](int depth, Json::parse_event_t, Json &) {
    require(depth <= 40, "catalog too deep");
    return true;
  });
  require(j.at("format") == 1 && j.at("schema") == 1 && j.at("extensions") == 1,
          "unsupported catalog");
  require(j.at("grid") == 0.25 && j.at("tiles").is_array(),
          "unsupported catalog grid");
  Catalog c;
  std::set<std::string> ids;
  std::map<std::string, std::vector<std::pair<uint64_t, uint64_t>>> slices;
  for (auto &t : j.at("tiles")) {
    auto name = t.at("pack").get<std::string>();
    require(name.size() == 69 && name.ends_with(".pack") &&
                name.find_first_not_of("0123456789abcdef") == 64,
            "invalid pack name");
    Tile r{path.parent_path() / name,
           t.at("offset").get<uint64_t>(),
           t.at("length").get<uint64_t>(),
           t.at("sha256"),
           t.at("id"),
           t.at("bounds").get<Bounds>(),
           t.at("display").get<Bounds>()};
    require(ids.insert(r.id).second && valid(r.bounds) && valid(r.display) &&
                r.sha256.size() == 64 && expectedTile(r) &&
                r.sha256.find_first_not_of("0123456789abcdef") ==
                    std::string::npos,
            "invalid tile identity");
    require(r.length >= 28 && r.length <= limits.tileBytes &&
                r.offset <= (uint64_t(1) << 31) &&
                r.length <= (uint64_t(1) << 31) - r.offset,
            "bad pack interval");
    slices[name].emplace_back(r.offset, r.length);
    c.tiles.push_back(r);
  }
  for (auto &[key, ranges] : slices) {
    auto &asset = j.at("assets").at(key);
    auto length = asset.at("bytes").get<uint64_t>();
    require(length > 0 && length <= (128ull << 20), "invalid pack length");
    std::sort(ranges.begin(), ranges.end());
    uint64_t end = 0;
    Json gaps = Json::array();
    for (auto [start, size] : ranges) {
      require(start >= end && start + size <= length,
              "overlapping or out-of-bounds pack interval");
      if (start > end)
        gaps.push_back({end, start - end});
      end = start + size;
    }
    if (length > end)
      gaps.push_back({end, length - end});
    require(gaps == asset.value("unused", Json::array()),
            "unaccounted pack bytes");
  }
  j.erase("tiles");
  c.metadata = std::move(j);
  return c;
}
std::vector<Tile> Catalog::query(Bounds b, bool display) const {
  require(valid(b), "invalid query");
  std::vector<Tile> hits;
  for (const auto &t : tiles)
    if (intersects(b, display ? t.display : t.bounds))
      hits.push_back(t);
  return hits;
}
Stats read(const Tile &t, const Query &q, Visitor visit, Limits limits,
           std::stop_token cancel) {
  return readFrames(decodeWorking, 1, 5, q.level.value_or(detail(q.scale)), t,
                    q, visit, limits, cancel);
}
void verify(const Tile &t, Limits l, std::stop_token stop) {
  poll(stop);
  Input in(t, l);
  if (!t.sha256.empty())
    require(sha(in.get(0, in.size)) == t.sha256, "tile digest mismatch");
  for (unsigned i = 0; i < 5; i++) {
    Query q;
    q.level = i;
    q.features = (i == 4);
    source::read(t, q, [](Feature &&) {}, l, stop);
  }
}
} // namespace osea::source

namespace osea::source {
using namespace vocabulary;
// Verify each emitted block against the decoded private rows before
// publication.
PublicFrame publicFrame(const Block &block, const Omitted &omit, unsigned &kept,
                        const Placement &placement, Shoreline *shore) {
  const Limits limits;
  const auto limit = block.kind ? limits.blockBytes : limits.surfaceBytes;
  require(block.kind <= 1 && block.count &&
              block.count <= (block.kind ? 64u : 2u) && block.size &&
              block.size <= limit &&
              block.compressed.size() <= limits.blockBytes,
          "bad working block");
  Bytes input(block.size);
  auto &data = block.compressed;
  require(ZSTD_findFrameCompressedSize(data.data(), data.size()) ==
                  data.size() &&
              ZSTD_decompress(input.data(), input.size(), data.data(),
                              data.size()) == block.size,
          "bad compressed input");
  std::vector<Feature> baseline(block.count);
  auto doc = decodeFrame(input, baseline, {});
  workingRows(doc, baseline, block.kind, block.scale, {});
  // A working cell can carry a deep-water preview hint. No public OSEA
  // water has a survey, even where ETOPO suggests a deep, open sea.
  if (!block.kind)
    for (auto &f : baseline)
      if (f.classCode == Class::KUnsurveyedArea)
        f.attributes["osea:reducePattern"] = false;
  auto removed = [&](const Feature &f) {
    // The surface already paints every mapped pond. Without a name or any
    // other fact, a second outline of it tells nobody anything.
    if (f.classCode == Class::KOsea_Water)
      return f.associations.empty() && f.attributes.size() == 1 && !f.geometry.empty() &&
             f.geometry.front().kind == Path::exterior &&
             std::ranges::none_of(f.source.items(), [](const auto &tag) {
               return tag.key() == "name" || tag.key().starts_with("name:") ||
                      tag.key().starts_with("seamark:");
             });
    return (f.classCode == Class::KBuilding || f.classCode == Class::KRoad) &&
           omit.contains(f.id);
  };
  kept = block.count - std::count_if(baseline.begin(), baseline.end(), removed);
  if (!kept) return {};
  if (kept != block.count) std::erase_if(baseline, removed);
  for (auto &f : baseline) {
    f.provenance = f.provenance.empty() ? Json(nullptr) : Json(f.provenance.at(2));
    if (block.muted && block.muted->contains(f.id)) f.ownsSymbol = false;
  }
  Bytes mask;
  if (placement) mask = placement(baseline, block);
  const FrameSpec spec{block.kind, block.scale, block.grid, block.origin};
  auto frame = encodeFrame(baseline, spec, mask, shore);
  require(frame.core.size() + frame.inspection.size() <= limit, "oversize public frame");
  return frame;
}

Json unpack(const Block &block, std::vector<Feature> &paths) {
  require(block.kind == 1 && block.count && block.count <= 64 && block.size &&
              block.size <= Limits{}.blockBytes,
          "bad working frame");
  Bytes buf(block.size);
  auto &data = block.compressed;
  require(ZSTD_decompress(buf.data(), buf.size(), data.data(), data.size()) ==
              block.size,
          "invalid compressed working frame");
  paths.resize(block.count);
  return decodeFrame(buf, paths, {});
}
void select(const Tile &tile, unsigned band, std::vector<Block> &out) {
  require(band >= 3 && band <= bands.size(), "invalid passage band");
  Input input(tile, {});
  const auto header = input.get(0, 28);
  require(le(header.data()) == 0x4145534f && le(&header[4]) == 0x10001 &&
              bbox(&header[8]) == tile.bounds,
          "invalid working tile");
  unsigned n = le(&header[24]);
  require(n >= 5 && n <= Limits{}.maxBlocks, "invalid source directory");
  auto dir = input.get(28, 36ull * n);
  uint64_t expected = 28 + dir.size();
  for (unsigned i = 0; i < n; ++i) {
    auto p = dir.data() + 36 * i;
    unsigned scale = le(p + 4), off = le(p + 24), size = le(p + 28);
    require(off == expected && size && size <= Limits{}.blockBytes &&
                expected + size <= input.size &&
                (i < 5 ? !p[0] && p[1] == i && !scale
                       : p[0] == 1 && !p[1] && scale),
            "bad source block");
    expected += size;
    // Every detail band can reuse the same corrected Full frame. A public
    // chart contains one surface, independent of its band table ordinal.
    if (i >= 5 || (band >= 4 && i == bands.back().surface))
      out.push_back({p[0], 0, le(p + 2, 2), scale, bbox(p + 8), le(p + 32),
                     input.get(off, size)});
  }
  require(expected == input.size, "trailing source data");
}
} // namespace osea::source
