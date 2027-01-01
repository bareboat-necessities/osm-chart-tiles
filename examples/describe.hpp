// Copyright (c) 2026 Mikhail Grushinskiy
#pragma once
#include <osea/reader.hpp>
// The JSON row that osea-inspect prints for one object.
inline osea::Json describe(const osea::Feature &f) {
  using osea::Json;
  Json j = {{"id", f.id},
            {"type", f.type},
            {"attributes", f.attributes},
            {"source", f.source},
            {"origin", f.provenance},
            {"owner", f.ownsSymbol}};
  if (f.anchor)
    j["anchor"] = {f.anchor->lonE7, f.anchor->latE7};
  for (auto &a : f.associations)
    j["links"].push_back({a.type, a.target});
  for (auto key : {"paths", "edges"}) {
    auto &paths =
        key == std::string("paths") ? f.geometry : f.realEdges;
    for (auto &path : paths) {
      Json p = Json::array({int(path.kind)});
      for (auto v : path.points) {
        p.push_back(v.lonE7);
        p.push_back(v.latE7);
      }
      j[key].push_back(std::move(p));
    }
  }
  return j;
}
