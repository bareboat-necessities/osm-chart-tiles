// Copyright (c) 2026 Mikhail Grushinskiy
#pragma once
#include "native.hpp"
namespace chart {
using Names = vector<string>;
inline J cfg(const string &name) { return readJson(config / (name + ".json")); }
// Only retained sheets contribute to new charts. Pin every component of
// those sheets even when the frozen working inventory lists extra inputs.
inline J basemapInputs(const J &manifest) {
  auto active = cfg("basemap");
  auto retained = manifest;
  J levels = J::object();
  for (const auto &[key, spec] : active.at("levels").items())
    levels[key] = manifest.at("levels").at(key);
  retained["levels"] = std::move(levels);
  check(retained == active, "incompatible basemap inputs");
  return retained;
}
// Each invocation processes a single frozen product.
inline const J &productPolicy() {
  static const auto p = cfg("coast");
  return p;
}
inline string market() { return productPolicy().value("product", "europe"); }
inline Box chartBounds() {
  return market() == "europe" ? Box{-45, 15, 75, 75}
                              : productPolicy().at("bounds").get<Box>();
}
inline Names keys(const J &obj) {
  Names result;
  for (auto &[name, v] : obj.items())
    result.push_back(name);
  return result;
}
inline string join(const Names &v, const string &sep) {
  string s;
  for (auto &n : v) {
    if (!s.empty())
      s += sep;
    s += n;
  }
  return s;
}
inline void cells(Box b, auto emit) {
  for (int x = floor(b[0] * 4); x < ceil(b[2] * 4); ++x)
    for (int y = floor(b[1] * 4); y < ceil(b[3] * 4); ++y)
      emit(Cell{x, y});
}
inline string bytes(const File &file, size_t limit = 128u << 20) {
  auto n = fs::file_size(file);
  check(n <= limit, "oversize " + file.string());
  string data(n, '\0');
  std::ifstream f(file, std::ios::binary);
  check(bool(f.read(data.data(), n)), "short " + file.string());
  return data;
}
string signature(const J &);
void grid(const File &, const File &, bool, const vector<File> & = {}, bool = false);
void discover(const File &, const File &);
J schedule(const J &plan, const J &sources, const J &work, size_t machines, size_t limit);
bool planning(const Names &);
bool publish(const Names &);
bool inspect(const Names &);
void seeds(const Names &);
J validateReports(const J &);
J seams(Box, const J &);
void matchSeams(const J &);
void attest(const osea::Tile &, J &);
void validateCatalog(const File &);
} // namespace chart
