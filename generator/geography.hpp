#pragma once
#include "native.hpp"

namespace chart {
// Only names, spot elevations and international land boundaries. All
// land/water geometry, lights and shipping data come from OSMSHP and OSM.
struct Reference {
  Object object;
  Component component;
};
using Geography = vector<Reference>;
Geography loadGeography(const File &cache, J &catalog);
bool keyLight(const J &tags);
unsigned passageScale(const string &kind, const J &tags, unsigned scale);
void selectPassage(const osea::Tile &, unsigned, vector<osea::source::Block> &);
} // namespace chart
