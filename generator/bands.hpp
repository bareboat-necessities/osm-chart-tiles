#pragma once
#include "geography.hpp"

namespace chart {
using Block = osea::source::Block;
struct Selection {
  osea::source::Omitted omitted;
  bool berthing = false;
};
Selection selectDetail(const osea::Tile &, vector<Block> &);
Bytes approachMask(const vector<osea::Feature> &, Box);
void regionalNames(const vector<const osea::Tile *> &, Box, unsigned,
                   const Geography &, const PassageIndex &, vector<Block> &);
Bytes encodeSections(Box, const vector<Block> &, unsigned band, size_t &raw);
Block surfaceBlock(Raw, Box, const string &, unsigned, int, bool, J *,
                   Raw originalLand = nullptr, std::span<const GridBank> = {});
inline constexpr std::array broadTolerance{.006, .0015, .00045};
using SheetReader = std::function<Geo(Box, unsigned)>;
SheetReader sheetReader(const File &);
struct BandPart {
  unsigned number = 0, count = 1;
};
void bandInputs(const File &, BandPart);
void publishBands(const File &, const File &, const File &, unsigned, BandPart);
void joinBands(const File &, const File &, const vector<File> &);
} // namespace chart
