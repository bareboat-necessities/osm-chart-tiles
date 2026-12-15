#include "geography.hpp"
#include <charconv>

namespace chart {
bool keyLight(const J &tags) {
  auto &type = str(tags, "seamark:type");
  if (type == "light_major")
    return true;
  // A long-range sector on a buoy does not make it a lighthouse.
  if (type != "lighthouse" && str(tags, "man_made") != "lighthouse" &&
      str(tags, "building") != "lighthouse" &&
      str(tags, "seamark:landmark:category") != "lighthouse")
    return false;
  for (auto &[key, value] : tags.items()) {
    if (!key.starts_with("seamark:light:") || !key.ends_with(":range"))
      continue;
    auto &s = value.get_ref<const string &>();
    double range{};
    auto end = s.data() + s.size();
    auto parsed = std::from_chars(s.data(), end, range);
    if (parsed.ec == std::errc{} && parsed.ptr == end && range >= 10 &&
        range <= 100)
      return true;
  }
  return false;
}
bool named(const J &t) {
  return !str(t, "name").empty() || !str(t, "seamark:name").empty() ||
         !str(t, "name:en").empty();
}

// Re-evaluate the existing working inventory at publication. Do not wait for
// the next monthly regional rebuild to pick up the new display thresholds.
unsigned passageScale(const string &k, const J &t, unsigned scale) {
  using std::max;
  auto &mark = str(t, "seamark:type");
  if (keyLight(t))
    return max(scale, 2000000u);
  if (k == "LandRegion" && str(t, "capital") == "yes")
    return max(scale, 50000000u);
  if (k == "LandRegion" && str(t, "place") == "city")
    return max(scale, 3000000u);
  if (k == "LandRegion" && str(t, "place") == "town")
    return max(scale, 900000u);
  if (k == "LandArea" && str(t, "place") == "island" && scale >= 1499999)
    return max(scale, scale >= 4999999 ? 50000000u : 6000000u);
  if (k == "IslandGroup")
    return max(scale, 5000000u);
  if (k == "SeaAreaNamedWaterArea" && named(t)) {
    if (one(str(t, "place"), {"sea", "ocean"}) ||
        one(str(t, "natural"), {"sea", "ocean"}))
      return max(scale, 30000000u);
    if (scale >= 499999)
      return max(scale, 3500000u);
    if (scale >= 259999)
      return max(scale, 1500000u);
    return max(scale, 700000u);
  }
  if (k == "Lake" && named(t) && scale >= 499999)
    return max(scale, 2000000u);
  if (k == "Fairway" || k == "NavigationLine" || k == "InshoreTrafficZone" ||
      k.starts_with("TrafficSeparation") || k.starts_with("DeepWater") ||
      k.starts_with("Separation") || k.starts_with("Recommended") ||
      k.starts_with("TwoWayRoute") || mark == "fairway")
    return max(scale, 700000u);
  if (k == "FerryRoute" && named(t) && scale >= 44999)
    return max(scale, 259999u);
  if ((one(k, {"River", "Canal", "Tideway"}) &&
       str(t, "waterway") != "stream") &&
      (named(t) || one(str(t, "boat"), {"yes", "designated"}) ||
       str(t, "ship") == "yes")) {
    if (scale >= 499999)
      return max(scale, 3500000u);
    if (scale >= 259999)
      return max(scale, 1000000u);
    return max(scale, k == "River" ? 349999u : 499999u);
  }
  return scale;
}
} // namespace chart
