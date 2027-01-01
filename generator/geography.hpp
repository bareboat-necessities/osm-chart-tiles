// Copyright (c) 2026 Mikhail Grushinskiy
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
unsigned lightScale(const J &tags);
bool shippingRoute(const string &kind);
bool limitClass(const string &kind);
unsigned passageScale(const string &kind, const J &tags, unsigned scale);
// Inspect the complete tile before choosing any close-scale views.
using DetailVisitor =
    std::function<void(const string &, const string &, const J &, bool,
                       const vector<osea::Path> &)>;
struct GridBank {
  bool vertical;
  int coordinate, low, high;
};
// Each Coastal worker fills disjoint cells before Overview and General read.
struct PassageCell {
  // Maximum promoted SCAMIN per working feature frame, in directory order.
  vector<unsigned> scales;
  // Only genuine Full shorelines coincident with a working-cell edge.
  vector<GridBank> banks;
  // Use WKB to move simplified water between encoder threads. Each band
  // consumes and releases its own polygons once.
  std::array<Bytes, 3> water;
};
using PassageIndex = map<Box, PassageCell>;
PassageCell selectPassage(const osea::Tile &, unsigned,
                          vector<osea::source::Block> &,
                          const DetailVisitor & = {});
} // namespace chart
