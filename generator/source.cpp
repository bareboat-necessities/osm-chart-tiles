#include "source.hpp"
#include "../src/frames.hpp"
namespace osea::source {
namespace {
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
  return readFrames(1, 5, q.level.value_or(detail(q.scale)), t, q, visit,
                    limits, cancel);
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
} // namespace osea

namespace osea::source {
// Working cells are already grouped by inclusive SCAMIN. Preserve the
// independent compressed frames and all their provenance without a transcode.
Json unpack(const Block &block, std::vector<Feature> &paths) {
  require(block.kind == 1 && block.count && block.count <= 64 &&
              block.size && block.size <= Limits{}.blockBytes, "bad working frame");
  Bytes buf(block.size);
  auto &data = block.compressed;
  require(ZSTD_decompress(buf.data(), buf.size(), data.data(), data.size()) == block.size,
          "invalid compressed working frame");
  paths.resize(block.count);
  return decodeFrame(buf, paths, {});
}
void select(const Tile &tile, unsigned band, unsigned minimum, std::vector<Block> &out) {
  require(band >= 3 && band <= bands.size(), "invalid passage band");
  Input input(tile, {});
  const auto header = input.get(0, 28);
  require(le(header.data()) == 0x4145534f && le(&header[4]) == 0x10001 &&
              bbox(&header[8]) == tile.bounds, "invalid working tile");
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
                       : p[0] == 1 && !p[1] && scale), "bad source block");
    expected += size;
    // Every detail band can reuse the same corrected Full frame. A public
    // chart contains one surface, independent of its band table ordinal.
    if (i < 5 ? band >= 4 && i == bands.back().surface : scale >= minimum)
      out.push_back({p[0], 0, le(p + 2, 2), scale, bbox(p + 8), le(p + 32),
                     input.get(off, size)});
  }
  require(expected == input.size, "trailing source data");
}
} // namespace osea::source
