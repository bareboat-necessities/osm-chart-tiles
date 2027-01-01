// Copyright (c) 2026 Mikhail Grushinskiy
#include "geography.hpp"
#include <charconv>

namespace chart {
unsigned lightScale(const J &tags) {
  auto &type = str(tags, "seamark:type");
  if (type == "light_major")
    return 10000000;
  // A long-range sector on a buoy does not make it a lighthouse. A light
  // named as one does.
  if (!lighthouse(tags))
    return 0;
  unsigned scale = 0;
  for (auto &[key, value] : tags.items()) {
    if (!key.starts_with("seamark:light:") || !key.ends_with(":range"))
      continue;
    // Accept the default group and numeric sectors only.
    auto group = std::string_view(key).substr(14);
    if (group != "range" &&
        (group.size() <= 6 || group.find_first_not_of("0123456789") != group.size() - 6))
      continue;
    auto &s = value.get_ref<const string &>();
    double range{};
    auto end = s.data() + s.size();
    auto parsed = std::from_chars(s.data(), end, range);
    if (parsed.ec == std::errc{} && parsed.ptr == end && range >= 10 &&
        range <= 100)
      scale = std::max(scale, range >= 20 ? 10000000u : 5000000u);
  }
  return scale;
}
bool shippingRoute(const string &k) {
  return k == "InshoreTrafficZone" || k.starts_with("TrafficSeparation") ||
         k.starts_with("DeepWater") || k.starts_with("Separation") ||
         k.starts_with("Recommended") || k.starts_with("TwoWayRoute");
}
bool named(const J &t) {
  return !str(t, "name").empty() || !str(t, "seamark:name").empty() ||
         !str(t, "name:en").empty();
}

// Re-evaluate the existing working inventory at publication. Do not wait for
// the next monthly regional rebuild to pick up the new display thresholds.
// Classes that classify assigns to mapped limits at sea.
bool limitClass(const string &k) {
  return one(k, {"TerritorialSeaArea", "ContiguousZone", "ExclusiveEconomicZone",
                 "ContinentalShelfArea", "StraightTerritorialSeaBaseline",
                 "AdministrationArea"});
}
unsigned passageScale(const string &k, const J &t, unsigned scale) {
  using std::max;
  if (auto light = lightScale(t))
    return max(scale, light);
  if (shippingRoute(k))
    return max(scale, 10000000u);
  if (k == "Fairway" || str(t, "seamark:type") == "fairway")
    return max(scale, named(t) || scale >= 259999 ? 5000000u : 2000000u);
  if (k == "NavigationLine")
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
  if (k == "SeaAreaNamedWaterArea" &&
      one(str(t, "water"), {"pond", "lake", "reservoir"}))
    return scale;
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
  if (k == "FerryRoute" && named(t) && scale >= 44999)
    return max(scale, 259999u);
  if (one(k, {"River", "Canal", "Tideway"}) && str(t, "waterway") != "stream") {
    // Keep explicitly classified shipping axes connected even where OSM
    // splits a long channel into short, unnamed ways at bridges and locks.
    if (one(str(t, "ship"), {"yes", "designated"}) ||
        one(str(t, "CEMT"), {"IV", "Va", "Vb", "VIa", "VIb", "VIc", "VII"}))
      return max(scale, 5000000u);
    if (one(str(t, "boat"), {"yes", "designated"}) ||
        one(str(t, "CEMT"), {"I", "II", "III"}))
      return max(scale, scale >= 349999 ? 5000000u : 2000000u);
    if (k != "Tideway" && (!boatEvidence(t) || str(t, "CEMT") == "0"))
      return scale;
    if (named(t)) {
      if (scale >= 349999)
        return max(scale, 5000000u);
      if (scale >= 259999)
        return max(scale, 2000000u);
      return max(scale, 700000u);
    }
  }
  return scale;
}
} // namespace chart
