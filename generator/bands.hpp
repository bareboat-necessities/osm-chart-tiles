#pragma once
#include "geography.hpp"

namespace chart {
using Block = osea::source::Block;
struct Selection {
  osea::source::Omitted omitted;
};
Selection selectDetail(const osea::Tile &, vector<Block> &);
Bytes approachMask(const vector<osea::Feature> &, Box);
void regionalNames(const vector<const osea::Tile *> &, Box, unsigned,
                   const Geography &, const PassageIndex &, vector<Block> &);
Bytes encodeSections(Box, const vector<Block> &, unsigned band, size_t &raw);
Block surfaceBlock(Raw, Box, const string &, unsigned, int, bool, J *,
                   Raw originalLand = nullptr, std::span<const GridBank> = {});
// Public surface indices are band-relative. Working cells retain the
// five original source frames, with Full shared by Approach and Harbor.
inline constexpr std::array broadLevels{"low", "medium", "high"};
inline constexpr std::array broadTolerance{.0015, .00045, .0001125};
static_assert(broadLevels.size() == broadTolerance.size());
using SheetReader = std::function<Geo(Box, unsigned)>;
SheetReader sheetReader(const File &);
struct BandPart {
  unsigned number = 0, count = 1;
};
void bandInputs(const File &, BandPart);
void publishBands(const File &, const File &, const File &, unsigned, BandPart);
void joinBands(const File &, const File &, const vector<File> &);
} // namespace chart
