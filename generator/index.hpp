// Copyright (c) 2026 Mikhail Grushinskiy
#pragma once
#include "native.hpp"
#include <osea/vocabulary.hpp>
// Collects the name index and the waterway network of one 15-degree square
// while its charts are encoded. docs/format.md describes both files.
namespace chart {
struct SquareIndex {
  struct Named {
    vector<string> names;
    string type;
    osea::Point position;
    unsigned scale{}, rank{};
    bool owned{}; // false until the chart with its symbol has been seen
  };
  struct Way {
    osea::Point a, b;
    string name, type;
    unsigned flags{};
    std::array<unsigned, 4> limits{}; // draught, beam, height, length in cm
  };
  struct Obstacle {
    vector<osea::Path> geometry;
    unsigned height{};
  };
  map<string, Named> named; // by OSM object
  vector<Way> ways;
  vector<Obstacle> obstacles;

  void collect(const vector<osea::Feature> &, unsigned band, unsigned scale);
  void merge(SquareIndex &&);
  // Save the files that have content and list them in the manifest.
  void write(J &manifest, const File &out, Box region);
};
} // namespace chart
