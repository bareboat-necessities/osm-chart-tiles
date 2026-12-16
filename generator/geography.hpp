#pragma once
#include "native.hpp"

namespace chart {
// Only names, spot elevations and international land boundaries. All
// land/water geometry, lights and shipping data come from OSMSHP and OSM.
struct Reference {
  Object object;
  Component component;
  // The worker doing the clipping owns its GEOS geometry and context.
  Bytes shape;
  bool label{};
};
using Geography = vector<Reference>;
Geography loadGeography(const File &cache, J &catalog);
bool keyLight(const J &tags);
unsigned passageScale(const string &kind, const J &tags, unsigned scale);
// Inspect the complete tile before choosing any close-scale views.
using DetailVisitor =
    std::function<void(const string &, const string &, const J &, bool,
                       const vector<osea::Path> &)>;
void selectPassage(const osea::Tile &, unsigned, vector<osea::source::Block> &,
                   const DetailVisitor & = {});
} // namespace chart
