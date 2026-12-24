#include "source.hpp"
#include "../src/public.hpp"
#include <unordered_map>
namespace osea::source {
namespace {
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
namespace {
using namespace vocabulary;
struct FrameWriter {
  std::unordered_map<std::string_view, uint32_t> index;
  Json pool = Json::array();
  Bytes body;
  uint32_t intern(std::string_view s) {
    auto [i, fresh] = index.emplace(s, index.size());
    if (fresh)
      pool.push_back(s);
    return i->second;
  }
  void head(uint32_t n, uint8_t tag = 0) {
    if (n < 24)
      body.push_back(tag + n);
    else {
      unsigned size = n <= 255 ? 1 : n <= 65535 ? 2 : 4;
      body.push_back(tag + (size == 1 ? 24 : size == 2 ? 25 : 26));
      while (size)
        body.push_back(uint8_t(n >> (8 * --size)));
    }
  }
  void array(uint32_t size) { head(size, 0x80); }
  void emit(const Json &v) { Json::to_cbor(v, body); }
  template <auto &entries> void key(const std::string &name) {
    if (auto id = uint16_t(lookup<entries>(name)))
      head(id);
    else {
      array(2);
      head(0);
      head(intern(name));
    }
  }
  void coded(std::string_view domain, const std::string &s) {
    if (auto id = valueCode(domain, s)) head(id);
    else head(intern(s), 0x20); // negative CBOR integer -1-index
  }
  static uint64_t packed(std::string_view s) {
    auto kind = std::string_view("nwr").find(s.front());
    uint64_t id{};
    auto end = s.data() + s.size();
    auto result = std::from_chars(s.data() + 1, end, id);
    require(kind < 3 && result.ec == std::errc{} && result.ptr == end &&
                id <= UINT64_MAX / 4, "invalid OSM identity");
    return id * 4 + kind;
  }
  void identity(const std::string &s) {
    auto slash = s.find('/');
    if (slash > 1 && slash != s.npos && s[1] >= '0' && s[1] <= '9' &&
        std::string_view("nwr").find(s.front()) != s.npos) {
      array(2);
      emit(packed(std::string_view(s).substr(0, slash)));
      head(intern(std::string_view(s).substr(slash)));
    } else emit(s);
  }
  void binary(const Bytes &bytes) {
    head(bytes.size(), 0x40);
    body.insert(body.end(), bytes.begin(), bytes.end());
  }
  void tags(const Feature &f, bool render) {
    auto core = [](const std::string &k) {
      return k == "name" || k.starts_with("name:") || k.starts_with("seamark:");
    };
    unsigned n = 0;
    for (auto &[k, v] : f.source.items())
      n += core(k) == render;
    array(2 * n);
    for (auto &[k, v] : f.source.items())
      if (core(k) == render) {
        key<sourceNames>(k);
        coded(k, v.get_ref<const std::string &>());
      }
  }
  Bytes finish(uint8_t fields) {
    Bytes result{uint8_t(0x80 + fields), 6};
    Json::to_cbor(pool, result);
    result.insert(result.end(), body.begin(), body.end());
    return result;
  }
};

struct PointWriter {
  Shoreline *shore = nullptr;
  std::vector<Point> literals;
  std::unordered_map<uint64_t, unsigned> first;
  static void var(Bytes &d, uint64_t n) {
    while (n >= 128) {
      d.push_back(uint8_t(n) | 128);
      n >>= 7;
    }
    d.push_back(uint8_t(n));
  }
  static uint64_t zig(int64_t n) {
    return n < 0 ? uint64_t(-2 * n - 1) : uint64_t(2 * n);
  }
  Bytes paths(const std::vector<Path> &paths) {
    Bytes data;
    var(data, paths.size());
    for (auto &path : paths) {
      auto &v = path.points;
      var(data, v.size() * 4 + path.kind);
      Point last{};
      for (size_t i = 0; i < v.size();) {
        auto p = v[i];
        uint64_t key = (uint64_t(uint32_t(p.lonE7)) << 32) | uint32_t(p.latE7);
        auto [at, fresh] = first.emplace(key, literals.size());
        auto index = at->second;
        size_t best = 1;
        bool reverse = false;
        if (!fresh)
          for (bool r : {false, true}) {
            size_t n = 1,
                   limit = std::min(v.size() - i,
                                    r ? index + 1 : literals.size() - index);
            while (n < limit && v[i + n] == literals[r ? index - n : index + n])
              ++n;
            if (n > best) {
              best = n;
              reverse = r;
            }
          }
        bool shared = false;
        if (shore && v.size() - i > best) {
          auto match = shore->first.find(key);
          if (match != shore->first.end()) {
            const size_t j = match->second;
            const auto &pool = shore->points;
            for (bool r : {false, true}) {
              size_t n = 1, limit = std::min(v.size() - i,
                                             r ? j + 1 : pool.size() - j);
              while (n < limit && v[i + n] == pool[r ? j - n : j + n])
                ++n;
              if (n > best) {
                shared = true;
                best = n;
                index = j;
                reverse = r;
              }
            }
          }
        }
        if (shared) {
          if (fresh)
            first.erase(at);
          shore->used = true;
          var(data, 2ull * index + 1);
          var(data, reverse);
          var(data, best);
        } else if (best >= 2) {
          var(data, 2ull * index + 1);
          var(data, 2 * best + reverse);
        } else {
          var(data, 2 * zig(int64_t(p.lonE7) - last.lonE7));
          var(data, zig(int64_t(p.latE7) - last.latE7));
          literals.push_back(p);
        }
        i += best;
        last = v[i - 1];
      }
    }
    return data;
  }
};
} // namespace

// Verify each emitted block against the decoded private rows before
// publication.
PublicFrame publicFrame(const Block &block, const Omitted &omit, unsigned &kept,
                        const DetailMask &simplify, Shoreline *shore) {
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
    return (f.classCode == Class::KBuilding || f.classCode == Class::KRoad) &&
           omit.contains(f.id);
  };
  kept = block.count - std::count_if(baseline.begin(), baseline.end(), removed);
  if (!kept) return {};
  FrameWriter w, info;
  for (auto &f : baseline) {
    Json time = f.provenance.empty() ? Json(nullptr) : Json(f.provenance.at(2));
    f.provenance = std::move(time);
    if (block.muted && block.muted->contains(f.id)) f.ownsSymbol = false;
  }
  PointWriter points;
  if (block.kind)
    points.shore = shore;
  w.array(kept);
  info.array(kept);
  for (size_t i = 0; i < block.count; ++i) {
    const auto &f = baseline[i];
    if (removed(f)) continue;
    const auto &row = doc.at(1).at(i);
    w.array(9);
    w.identity(f.id);
    w.key<classNames>(f.type);
    w.array(2 * (f.attributes.size() - block.kind));
    for (const auto &[k, v] : f.attributes.items()) {
      if (block.kind && k == "scaleMinimum") {
        require(v.is_number_unsigned() && v == block.scale, "inexact SCAMIN");
        continue;
      }
      w.key<attributeNames>(k);
      w.emit(v);
    }
    w.tags(f, true);
    w.array(2 * f.associations.size());
    for (auto &a : f.associations) {
      w.key<associationNames>(a.type);
      w.identity(a.target);
    }
    w.emit(row.at(6));
    w.emit(f.ownsSymbol);
    w.binary(points.paths(f.geometry));
    w.binary(points.paths(f.realEdges));
    info.array(2);
    info.tags(f, false);
    info.emit(f.provenance);
  }
  if (kept != block.count) std::erase_if(baseline, removed);
  w.binary(simplify && !block.kind ? simplify(baseline, block.bounds)
                                   : Bytes{});
  if (!block.kind && shore) {
    shore->points = std::move(points.literals);
    shore->first = std::move(points.first);
  }
  PublicFrame frame{w.finish(4), info.finish(3)};
  require(frame.core.size() + frame.inspection.size() <= limit,
          "oversize public frame");
  std::vector<Feature> check(kept);
  auto budget =
      decodePublic(frame.core, check, block.kind, block.scale, {}, limits,
                   false, points.shore ? &shore->points : nullptr);
  decodeInspection(frame.inspection, check, {}, budget);
  require(check == baseline, "public frame changed ordered features");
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
