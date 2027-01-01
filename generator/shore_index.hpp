// Copyright (c) 2026 Mikhail Grushinskiy
#pragma once
#include "native.hpp"

namespace chart {
// Entries stay in original clipping order. The R-tree only identifies
// candidate pages. Intersection and minimum extent use the source doubles.
class ShoreIndex {
public:
  struct Entry {
    Box b;
    int id;
  };
  explicit ShoreIndex(vector<Entry>);
  vector<int> query(Box window, double tolerance) const;
private:
  struct Data;
  std::shared_ptr<const Data> data;
};
} // namespace chart
