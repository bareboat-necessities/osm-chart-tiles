#pragma once
#include <osea/reader.hpp>
#include <span>
#include <unordered_map>
#include <unordered_set>
// Multi-resolution working cells belong to the regional generator only.
namespace osea::source {
using Omitted = std::unordered_set<std::string>;
struct Block {
  unsigned kind, lod, count, scale;
  Bounds bounds;
  size_t size;
  std::vector<uint8_t> compressed;
  unsigned localScale = 0;
  unsigned coreBytes = 0, coreRaw = 0;
  // Features of this block that another cell labels.
  const Omitted *muted = nullptr;
};
// Return the number of retained rows separately. The input block stays valid.
struct PublicFrame {
  std::vector<uint8_t> core, inspection;
};
using DetailMask =
    std::function<std::vector<uint8_t>(const std::vector<Feature> &, Bounds)>;
// Indices are into the surface literal stream of this tile only.
struct Shoreline {
  std::vector<Point> points;
  std::unordered_map<uint64_t, unsigned> first;
  bool used = false;
};
PublicFrame publicFrame(const Block &, const Omitted &, unsigned &kept,
                        const DetailMask & = {}, Shoreline * = nullptr);
void select(const Tile &, unsigned band, std::vector<Block> &);
Json unpack(const Block &, std::vector<Feature> &);
struct Query : osea::Query {
  std::optional<unsigned> level;
  // Optional per-frame upper bounds for publication. The caller still
  // applies the passage policy to individual rows within a matching frame.
  std::span<const unsigned> passageScales;
};
struct Catalog {
  Json metadata;
  std::vector<Tile> tiles;
  static Catalog open(const std::filesystem::path &, Limits = {});
  std::vector<Tile> query(Bounds, bool includeDisplay = true) const;
};
Stats read(const Tile &, const Query &, Visitor, Limits = {},
           std::stop_token = {});
void verify(const Tile &, Limits = {}, std::stop_token = {});
} // namespace osea::source
