#pragma once
#include <osea/reader.hpp>
#include <unordered_set>
// Multi-resolution working cells belong to the regional generator only.
namespace osea::source {
struct Block {
  unsigned kind, lod, count, scale;
  Bounds bounds;
  size_t size;
  std::vector<uint8_t> compressed;
};
using Omitted = std::unordered_set<std::string>;
// Return the number of retained rows separately. The input block stays valid.
std::vector<uint8_t> publicFrame(const Block &, const Omitted &, unsigned &kept);
void select(const Tile &, unsigned band, std::vector<Block> &);
Json unpack(const Block &, std::vector<Feature> &);
struct Query : osea::Query {
  std::optional<unsigned> level;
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
