#include "pipeline.hpp"
#include <cmath>

namespace chart {
namespace {
constexpr Box published{-45, 15, 75, 75};

bool permitted(const J &t) {
  if (one(str(t, "boat"), {"yes", "designated", "permissive"}) ||
      one(str(t, "motorboat"), {"yes", "designated", "permissive"}) ||
      one(str(t, "ship"), {"yes", "designated", "permissive"}) ||
      one(str(t, "canoe"), {"yes", "designated", "permissive"}))
    return true;
  return false;
}

bool inlandCandidate(const J &t, Raw g, bool connected) {
  const auto w = str(t, "waterway");
  if (one(w, {"river", "canal", "fairway", "lock_gate"}) &&
      str(t, "boat") != "no" && str(t, "intermittent") != "yes" &&
      (connected || hasFeatureName(t) || one(w, {"lock_gate", "fairway"})))
    return true;
  if (permitted(t) && (!w.empty() || water(t))) return true;
  if (one(str(t, "leisure"), {"marina", "slipway"}) ||
      str(t, "route") == "ferry") return true;
  if (!water(t) || dim(g) != 2 ||
      !one(str(t, "water"), {"", "lake", "reservoir", "basin"}))
    return false;
  auto b = extent(g);
  // Local equal-area approximation is only a selection threshold, never
  // authoritative lake dimensions or navigability.
  auto metres2 = area(g) * 111320. * 111320. *
                  std::cos((b[1] + b[3]) * .008726646259971648);
  return metres2 >= 5e6;
}

bool marineCandidate(const J &t) {
  for (auto &[k, v] : t.items())
    if (k.starts_with("seamark:")) return true;
  return one(str(t, "man_made"), {"offshore_platform", "wreck", "lighthouse",
                                  "beacon", "buoy"}) ||
         one(str(t, "route"), {"ferry", "shipping", "ship"}) ||
         str(t, "submarine") == "yes" || str(t, "location") == "offshore" ||
         str(t, "boundary") == "marine_protected_area" ||
         str(t, "maritime") == "yes";
}
} // namespace

// Accept a dated OSM snapshot. It can be a filtered planet extract or a
// regional PBF. Incomplete regional objects are rejected by ingest and
// reported. Only geometry-supported quarter-degree cells are emitted,
// so an empty ocean rectangle never becomes detail charts.
void discover(const File &pbf, const File &target) {
  map<Cell, unsigned> selected;
  auto envelope = rect(published);
  auto inlandScope = polygon(cfg("inland").at("selection").at("envelope")
                                 .get<vector<XY>>());
  auto network = connectedWaterways(pbf);
  auto record = [&](const string &id, const J &tags, const J &, Raw shape) {
    bool connected = id.starts_with("w") && network.contains(std::stoull(id.substr(1)));
    bool inland = inlandCandidate(tags, shape, connected);
    bool marine = marineCandidate(tags);
    if (!inland && !marine) return;
    if (!intersects(shape, envelope.get())) return;
    auto mark = [&](Raw g, unsigned reason) {
      auto extentBox = extent(g);
      // Cell enumeration is half-open, including standalone points exactly
      // at a grid coordinate. Geometry predicates reject bbox-only hits.
      for (int x = floor(extentBox[0] * 4); x <= floor(extentBox[2] * 4); ++x)
        for (int y = floor(extentBox[1] * 4); y <= floor(extentBox[3] * 4); ++y) {
          auto b = bounds(x, y);
          if (!owns(published, {b[0], b[1]})) continue;
          if (dim(g) == 0) {
            bool owner = false;
            each(g, [&](Raw part) { owner |= owns(b, anchor(part)); });
            if (owner) selected[{x, y}] |= reason;
          } else if (intersects(g, rect(b).get()))
            selected[{x, y}] |= reason;
        }
    };
    auto select = [&](Raw scope, unsigned reason) {
      // Route relations can legitimately combine an area with linear side
      // channels. GEOS precision overlay rejects a mixed-dimension collection,
      // so clip its atomic members and retain each supported dimension.
      each(shape, [&](Raw primitive) {
        if (!intersects(primitive, scope)) return;
        auto part = clip(primitive, scope);
        if (!empty(part.get())) mark(part.get(), reason);
      });
    };
    if (marine) select(envelope.get(), 2);
    if (inland && intersects(shape, inlandScope.get()))
      select(inlandScope.get(), 1);
  };
  auto evidence = ingest({pbf}, 0, 1, record, true, {published});
  J result = {{"schema", 1}, {"bounds", published}, {"sha256", digest(pbf)},
              {"bytes", fs::file_size(pbf)}, {"ingest", evidence},
              {"cells", J::array()}};
  for (auto &[key, classes] : selected)
    result["cells"].push_back({key, classes});
  save(target, serial(result));
  std::cout << selected.size() << " discovered cells\n";
}
} // namespace chart
