// Copyright (c) 2026 Mikhail Grushinskiy
#pragma once
#include "geography.hpp"

namespace chart {
using Block = osea::source::Block;
struct Selection {
  osea::source::Omitted omitted;
};
// Labels a working cell claims but another cell shows.
struct Muted {
  map<Box, osea::source::Omitted> cells;
  const osea::source::Omitted *at(const Box &b) const {
    auto it = cells.find(b);
    return it == cells.end() ? nullptr : &it->second;
  }
  bool contains(const Box &b, const string &id) const {
    auto *ids = at(b);
    return ids && ids->contains(id);
  }
};
Selection selectDetail(const osea::Tile &, vector<Block> &);
Bytes approachMask(const vector<osea::Feature> &, Box);
Bytes placeBlock(vector<osea::Feature> &, const Block &, Box tile, bool approach);
void regionalNames(const vector<const osea::Tile *> &, Box, unsigned,
                   const Geography &, const PassageIndex &, const Muted &,
                   vector<Block> &);
Bytes encodeChart(Box, const vector<Block> &, unsigned views, bool shared);
Block surfaceBlock(Raw, Box, const string &, unsigned, int, bool, J *,
                   Raw originalLand = nullptr, std::span<const GridBank> = {}, int32_t grid = 1);
// Public surface indices are band-relative. Both detailed views use Full.
inline constexpr std::array broadLevels{"low", "medium", "high"};
inline constexpr std::array broadTolerance{.0015, .00045, .0001125};
// Regional water corrections are independent, unsimplified Full-resolution
// OSM polygons. Keep their own budget so dense lakes and canals do not
// exhaust a whole chart's 8 MiB frame when the sea shoreline gets finer.
inline constexpr std::array waterTolerance{.006, .0015, .00045};
static_assert(broadLevels.size() == broadTolerance.size() &&
              broadLevels.size() == waterTolerance.size());
using SheetReader = std::function<Geo(Box, unsigned)>;
SheetReader sheetReader(const File &);
struct BandPart {
  unsigned number = 0, count = 1;
};
inline string releaseUrl(const string &tail) {
  return "https://github.com/bareboat-necessities/osm-chart-tiles/releases/download/" + tail;
}
void bandInputs(const File &, BandPart);
void publishBands(const File &, const File &, const File &, unsigned, BandPart);
// Write the catalog and depth files that clients download. The key is optional.
void clientCatalog(const File &index, const File &out, const File &key);
void joinBands(const File &, const File &, const vector<File> &);
} // namespace chart
