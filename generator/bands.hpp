#pragma once
#include "geography.hpp"

namespace chart {
using Block = osea::source::Block;
osea::source::Omitted selectApproach(const osea::Tile &, vector<Block> &);
void regionalNames(const vector<const osea::Tile *> &, Box, unsigned,
                   const Geography &, vector<Block> &);
Bytes encodeSections(Box, const vector<Block> &, unsigned band, size_t &raw);
Block surfaceBlock(Raw, Box, const string &, unsigned, int, bool, J *);
inline constexpr std::array broadTolerance{.006, .0015, .00045};
using SheetReader = std::function<Geo(Box, unsigned)>;
SheetReader sheetReader(const File &);
void publishBands(const File &, const File &, const File &);
} // namespace chart
