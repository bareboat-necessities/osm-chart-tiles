#pragma once
#include "native.hpp"

namespace chart {
using Block = osea::source::Block;
void regionalNames(const vector<const osea::Tile *> &, Box, unsigned, vector<Block> &);
Bytes encodeSections(Box, const vector<Block> &, unsigned band, size_t &raw);
Block surfaceBlock(Raw, Box, const string &, unsigned, int, bool, J *);
using SheetReader = std::function<Geo(Box)>;
SheetReader sheetReader(const File &, unsigned);
void publishBands(const File &, const File &, const File &);
} // namespace chart
