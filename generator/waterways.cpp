// Copyright (c) 2026 Mikhail Grushinskiy
#include "native.hpp"
#include <charconv>
#include <queue>

namespace chart {
namespace {
bool allowed(const J &t, const string &key) {
  return one(str(t, key), {"yes", "designated", "permissive"});
}
bool excluded(const J &t) {
  return one(str(t, "usage"),
             {"irrigation", "drainage", "headrace", "tailrace"}) ||
         one(str(t, "intermittent"), {"yes", "true", "1"}) ||
         one(str(t, "seasonal"), {"yes", "dry_season", "wet_season"}) ||
         str(t, "disused") == "yes" || str(t, "abandoned") == "yes" ||
         str(t, "boat") == "no" || str(t, "navigable") == "no" ||
         one(str(t, "access"), {"no", "private"}) ||
         (allowed(t, "canoe") && str(t, "motorboat") == "no");
}
double width(const J &t) {
  auto &s = str(t, "width");
  if (s.empty())
    return 0;
  double v{};
  auto end = s.data() + s.size();
  auto [p, ec] = std::from_chars(s.data(), end, v);
  if (ec != std::errc{} || !(v > 0 && v < 100000))
    return 0;
  while (p != end && *p == ' ')
    ++p;
  std::string_view unit(p, end - p);
  if (unit == "ft" || unit == "'")
    return v * .3048;
  return unit.empty() || unit == "m" ? v : 0;
}
using Node = std::array<int, 2>;
Node point(Raw g) {
  double x, y;
  check(GEOSGeomGetX_r(ctx(), g, &x) && GEOSGeomGetY_r(ctx(), g, &y),
        "channel point");
  return {e7(x), e7(y)};
}
struct Index {
  GEOSSTRtree *tree = GEOSSTRtree_create_r(ctx(), 10);
  ~Index() { GEOSSTRtree_destroy_r(ctx(), tree); }
  void insert(Object *o) {
    GEOSSTRtree_insert_r(ctx(), tree, o->geometry.get(), o);
  }
  vector<Object *> query(Raw g) const {
    vector<Object *> found;
    GEOSSTRtree_query_r(
        ctx(), tree, g,
        [](void *item, void *out) {
          static_cast<vector<Object *> *>(out)->push_back(
              static_cast<Object *>(item));
        },
        &found);
    return found;
  }
};
bool channel(const Object &o) {
  return std::ranges::any_of(
      o.roles, [](auto &r) { return one(r.kind, {"River", "Canal"}); });
}
} // namespace
bool boatEvidence(const J &t) {
  if (one(str(t, "CEMT"),
          {"I", "II", "III", "IV", "Va", "Vb", "VIa", "VIb", "VIc", "VII"}) ||
      one(str(t, "route"), {"motorboat", "waterway", "fairway"}) ||
      str(t, "waterway") == "fairway" || str(t, "seamark:type") == "fairway" ||
      str(t, "lock") == "yes")
    return true;
  if (str(t, "disused") == "yes" || str(t, "abandoned") == "yes")
    return false;
  // Class zero is used for recreational boating in the Dutch and German
  // inventories. It does not confer commercial passage visibility.
  if (str(t, "CEMT") == "0" && !excluded(t))
    return true;
  return allowed(t, "ship") || allowed(t, "motorboat") ||
         allowed(t, "sailboat") ||
         (str(t, "boat") != "no" &&
          (allowed(t, "boat") || allowed(t, "navigable")));
}

bool discoveryChannel(const J &t, Raw g) {
  if (boatEvidence(t))
    return true;
  if (excluded(t))
    return false;
  const auto &w = str(t, "waterway");
  if (!one(w, {"river", "riverbank", "canal"}) &&
      !one(str(t, "water"), {"river", "canal"}))
    return false;
  double size = width(t);
  if (size > 0)
    return size >= 30;
  if (w == "canal" && hasFeatureName(t))
    return true;
  if (g && dim(g) == 2 &&
      (one(w, {"river", "riverbank", "canal"}) ||
       one(str(t, "water"), {"river", "canal"}))) {
    auto shape = metres(surface(clone(g)).get(), anchor(g));
    double perimeter;
    check(GEOSLength_r(ctx(), shape.get(), &perimeter),
          "discovery bank perimeter");
    return perimeter > 0 && 2 * area(shape.get()) / perimeter >= 30;
  }
  return false;
}
bool networkCandidate(const J &t) {
  return boatEvidence(t) ||
         (!excluded(t) &&
          (str(t, "waterway") == "canal"
               ? !width(t) || width(t) >= 15
               : str(t, "waterway") == "river" && width(t) >= 15));
}

// Work on complete geometries inside the padded window before building the
// channel index. No derived properties are added to the original OSM tags.
void selectWaterways(vector<Object *> &objects, XY center, J &stats) {
  const auto limits =
      policy.at("riverWidthsMetres").get<std::array<double, 6>>();
  check(limits.back() > 0 && std::is_sorted(limits.rbegin(), limits.rend()),
        "river widths");
  constexpr int scales[] = {5000000, 2000000, 700000, 200000, 65000, 15000};
  const auto leisure = policy.at("recreationalCanals").get<set<string>>();
  Index banks, facilities;
  map<Object *, Geo> boundaries;
  set<string> routes;
  map<Node, vector<size_t>> links;
  set<Node> terminals;
  struct Edge {
    Object *o;
    Node a, b;
    double metres;
    int scale;
  };
  vector<Edge> edges;
  for (auto *o : objects) {
    auto &t = o->tags;
    o->riverScale = 0;
    if (one(str(t, "route"), {"motorboat", "waterway", "fairway"}) &&
        o->origin.size() > 3)
      for (auto &m : o->origin.at(3))
        routes.insert(m.at(0).get<string>());
    if (dim(o->geometry.get()) == 2 && water(t) && channel(*o))
      banks.insert(o);
    if (one(str(t, "waterway"),
            {"fairway", "lock_gate", "lock", "marina", "harbour"}) ||
        one(str(t, "water"), {"lake", "reservoir", "lock", "dock"}) ||
        str(t, "leisure") == "marina" || str(t, "seamark:type") == "fairway")
      facilities.insert(o);
  }
  for (auto *o : objects) {
    auto &t = o->tags;
    if (!channel(*o)) {
      if (str(t, "waterway") != "stream" || !routes.contains(o->key))
        continue;
      o->roles.push_back({"River"});
    }
    auto g = o->geometry.get();
    bool explicitUse = boatEvidence(t) || routes.contains(o->key);
    bool line = type(g) == GEOS_LINESTRING;
    bool stream = str(t, "waterway") == "stream";
    bool blocked = excluded(t) || stream;
    double w = width(t);
    bool near = false;
    if (!blocked && !explicitUse) {
      for (auto *f : facilities.query(g))
        if (intersects(f->geometry.get(), g)) {
          near = true;
          break;
        }
      if (line && !w) {
        // Median of five inscribed diameters is conservative on off-centre
        // axes. A single confluence or crossing cannot widen the whole way.
        std::array<double, 5> samples{};
        for (int i = 0; i < 5; ++i) {
          auto p = take(GEOSInterpolateNormalized_r(ctx(), g, (i + .5) / 5));
          for (auto *b : banks.query(p.get())) {
            auto bg = b->geometry.get();
            if (!intersects(bg, p.get()))
              continue;
            auto mp = metres(p.get(), center);
            auto &bank = boundaries[b];
            if (!bank)
              bank = boundary(metres(surface(clone(bg)).get(), center).get());
            double d;
            check(GEOSDistance_r(ctx(), mp.get(), bank.get(), &d),
                  "river bank");
            samples[i] = std::max(samples[i], 2 * d);
          }
        }
        std::sort(samples.begin(), samples.end());
        w = samples[2];
      } else if (dim(g) == 2 && !w) {
        auto shape = metres(surface(clone(g)).get(), center);
        double perimeter;
        check(GEOSLength_r(ctx(), shape.get(), &perimeter), "bank perimeter");
        if (perimeter > 0)
          w = 2 * area(shape.get()) / perimeter;
      }
    }
    bool canal = str(t, "waterway") == "canal" || str(t, "water") == "canal";
    int scale = 65000;
    for (size_t i = 0; i < limits.size(); ++i)
      if (w >= limits[i]) {
        scale = scales[i];
        break;
      }
    if (explicitUse)
      o->riverScale = -1;
    else if (!blocked) {
      if (w >= 30 || (near && (!w || w >= limits.back())) ||
          (canal &&
           ((!w && hasFeatureName(t)) || leisure.contains(str(t, "name"))))) {
        o->riverScale = scale;
      }
    }
    if (!line || (blocked && !explicitUse))
      continue;
    auto a = point(take(GEOSGeomGetStartPoint_r(ctx(), g)).get());
    auto b = point(take(GEOSGeomGetEndPoint_r(ctx(), g)).get());
    if (o->riverScale) {
      terminals.insert(a);
      terminals.insert(b);
    } else if (!w || w >= limits.back()) {
      double length;
      check(GEOSLength_r(ctx(), metres(g, center).get(), &length),
            "channel length");
      links[a].push_back(edges.size());
      links[b].push_back(edges.size());
      edges.push_back({o, a, b, length, scale});
      if (w >= limits[4])
        o->riverScale = scale;
    }
  }
  // A known medium-width reach may join a terminal directly. For gaps
  // with missing widths, find paths between different established endpoints.
  // Bound the entire path, including all ways split at bridges and locks.
  struct Visit {
    double distance;
    Node root;
    size_t via;
  };
  map<Node, Visit> best;
  using Step = pair<double, Node>;
  std::priority_queue<Step, vector<Step>, std::greater<Step>> queue;
  for (auto n : terminals)
    if (links.contains(n)) {
      best[n] = {0, n, edges.size()};
      queue.push({0, n});
    }
  constexpr double maxGap = 2000;
  while (!queue.empty()) {
    auto [d, n] = queue.top();
    queue.pop();
    if (d != best.at(n).distance)
      continue;
    for (auto i : links.at(n)) {
      auto &e = edges[i];
      auto other = e.a == n ? e.b : e.a;
      auto distance = d + e.metres;
      if (distance > maxGap ||
          (best.contains(other) && best.at(other).distance <= distance))
        continue;
      best[other] = {distance, best.at(n).root, i};
      queue.push({distance, other});
    }
  }
  auto retain = [&](Node n) {
    while (best.at(n).via != edges.size()) {
      auto &e = edges[best.at(n).via];
      if (!e.o->riverScale)
        e.o->riverScale = e.scale;
      n = e.a == n ? e.b : e.a;
    }
  };
  for (auto &e : edges)
    if (!terminals.contains(e.a) && !terminals.contains(e.b))
      e.o->riverScale = 0;
  for (auto &e : edges) {
    if (!best.contains(e.a) || !best.contains(e.b))
      continue;
    auto a = best.at(e.a), b = best.at(e.b);
    if (a.root == b.root || a.distance + b.distance + e.metres > maxGap)
      continue;
    if (!e.o->riverScale)
      e.o->riverScale = e.scale;
    retain(e.a);
    retain(e.b);
  }
  for (auto *o : objects)
    if (channel(*o) && !o->riverScale) {
      std::erase_if(o->roles,
                    [](auto &r) { return one(r.kind, {"River", "Canal"}); });
      o->riverScale = -2;
      if (o->roles.empty()) {
        add(stats, "candidates");
        add(stats["rejections"], "minor-waterway");
      }
    }
}
static bool nautical(const Object &o) {
  auto &t = o.tags;
  return o.riverScale > 0 || o.riverScale == -1 || boatEvidence(t) ||
         one(str(t, "water"),
             {"canal", "dock", "lagoon", "lock", "tidal_channel"}) ||
         one(str(t, "waterway"),
             {"fairway", "dock", "marina", "lock_gate", "tidal_channel"}) ||
         one(str(t, "leisure"), {"marina", "slipway"}) ||
         one(str(t, "route"), {"ferry", "shipping"}) ||
         one(str(t, "tidal"), {"yes", "true", "1"}) || t.contains("mooring") ||
         t.contains("harbour") || t.contains("anchorage") ||
         std::ranges::any_of(
             t.items(),
             [](auto &kv) { return kv.key().starts_with("seamark:"); }) ||
         std::ranges::any_of(o.roles, [](auto &r) {
           return r.near == -1 || r.kind.ends_with("Buoy") ||
                  r.kind.ends_with("Beacon") || r.kind.starts_with("Light") ||
                  one(r.kind, {"Bridge",
                               "CableSubmarine",
                               "CableOverhead",
                               "ShorelineConstruction",
                               "CautionArea",
                               "FoulGround",
                               "Sounding",
                               "Pontoon",
                               "Rapids",
                               "Dam",
                               "Waterfall",
                               "osea:Whitewater",
                               "Gate",
                               "osea:Mooring",
                               "RescueStation",
                               "osea:Shoal",
                               "RestrictedArea",
                               "HarbourFacility",
                               "FerryRoute",
                               "Fairway",
                               "Berth",
                               "MooringArea",
                               "AnchorageArea",
                               "Wreck",
                               "Obstruction",
                               "UnderwaterAwashRock",
                               "LockBasin",
                               "DockArea",
                               "FloatingDock",
                               "NavigationLine",
                               "SmallCraftFacility"});
         });
}

// Classify complete inland polygons before constructing land holes and the
// shoreline index. Use the same padded evidence on both sides of a seam.
void selectLakes(vector<Object *> &objects, vector<Object *> &waters,
                 Box window, J &stats) {
  auto limits = policy.at("lakeAreasMetres2").get<std::array<double, 4>>();
  check(limits.front() > 0 && std::ranges::is_sorted(limits), "lake areas");
  Index evidence;
  for (auto *o : objects) {
    o->lakeScale = 0;
    if (nautical(*o)) evidence.insert(o);
  }
  std::erase_if(waters, [&](Object *o) {
    auto &t = o->tags;
    if (!one(str(t, "water"), {"lake", "pond", "reservoir"}) &&
        str(t, "landuse") != "reservoir") return false;
    auto g = o->geometry.get();
    auto b = o->fullArea ? o->box : extent(g);
    double size = (o->fullArea ? o->fullArea : area(g)) * 111320. * 111320. *
                  std::cos((b[1] + b[3]) * .008726646259971648);
    if (size >= limits[3] || nautical(*o)) return false;
    // Long thin lakes may extend beyond the available context. Never
    // discard one on partial evidence from just one end.
    if (b[2] - b[0] >= (window[2] - window[0] - .25) * .5 ||
        b[3] - b[1] >= (window[3] - window[1] - .25) * .5) return false;
    for (auto *other : evidence.query(g))
      if (intersects(g, other->geometry.get())) return false;
    if (size >= limits[1] || (size >= limits[0] && hasFeatureName(t))) {
      o->lakeScale = size >= limits[2] ? 200000 : 65000;
      return false;
    }
    std::erase_if(o->roles, [](auto &r) {
      return one(r.kind, {"Lake", "osea:Water", "SeaAreaNamedWaterArea"});
    });
    if (o->roles.empty()) {
      add(stats, "candidates");
      add(stats["rejections"], "minor-lake");
    }
    return true;
  });
}
// Rank connected water components, not individual OSM rows. A lake can
// appear in both the Full basemap and multiple overlapping corrections.
// Only change complete components inside one cell, beyond the road and
// building search radius of every neighbouring cell.
void trimIsolatedLakes(Geo &land, Geo &wet, const vector<Object *> &objects,
                       vector<Object *> &waters, Box cell, Box window,
                       double contextMetres, J &stats) {
  auto &rules = policy.at("isolatedLakes");
  auto percent = rules.at("dropPercent").get<int>();
  auto minimum = rules.at("minAreaMetres2").get<double>();
  auto maximum = rules.at("maxAreaMetres2").get<double>();
  auto distance = rules.at("shoreDistanceMetres").get<double>();
  check(percent >= 0 && percent <= 100 && minimum >= 0 &&
            minimum <= maximum && distance > 0,
        "isolated lake policy");
  if (empty(wet.get()))
    return;
  XY origin{(cell[0] + cell[2]) / 2, (cell[1] + cell[3]) / 2};
  struct Basin {
    Raw shape;
    Box box;
    double size;
    vector<Object *> rows;
  };
  vector<Basin> small;
  vector<Geo> open;
  double dx =
      contextMetres /
      (110000 * std::cos(std::max(std::abs(cell[1]), std::abs(cell[3])) *
                         .017453292519943));
  double dy = contextMetres / 110000;
  each(wet.get(), [&](Raw part) {
    if (dim(part) != 2)
      return;
    auto b = extent(part);
    double size = area(part) * 111320. * 111320. *
                  std::cos((b[1] + b[3]) * .008726646259971648);
    if (size >= maximum || b[0] <= window[0] + 1e-7 ||
        b[1] <= window[1] + 1e-7 || b[2] >= window[2] - 1e-7 ||
        b[3] >= window[3] - 1e-7) {
      open.push_back(metres(part, origin));
      return;
    }
    if (b[0] > cell[0] + dx && b[1] > cell[1] + dy && b[2] < cell[2] - dx &&
        b[3] < cell[3] - dy && GEOSGetNumInteriorRings_r(ctx(), part) == 0)
      small.push_back({part, b, size, {}});
  });
  if (small.empty())
    return;
  auto coast = collect(std::move(open), GEOS_MULTIPOLYGON);
  Prepared shoreline(coast.get());
  Index evidence;
  for (auto *o : objects)
    if (water(o->tags) || nautical(*o) || o->tags.contains("waterway") ||
        str(o->tags, "natural") == "coastline" || island(o->tags))
      evidence.insert(o);
  std::erase_if(small, [&](Basin &lake) {
    if (lake.size >= minimum && !empty(coast.get())) {
      auto metric = metres(lake.shape, origin);
      if (shoreline.within(metric.get(), distance))
        return true;
    }
    for (auto *o : evidence.query(lake.shape)) {
      Raw g = o->geometry.get();
      if (!intersects(lake.shape, g))
        continue;
      const auto &t = o->tags;
      if (nautical(*o) || o->riverScale || t.contains("waterway") ||
          !water(t) ||
          !one(str(t, "water"), {"", "lake", "pond", "reservoir", "wastewater",
                                  "reflecting_pool", "pool"}) ||
          str(t, "landuse") == "basin" || dim(g) != 2 ||
          std::ranges::any_of(o->roles,
                              [](const Role &r) {
                                return !one(r.kind, {"Lake", "osea:Water",
                                                     "SeaAreaNamedWaterArea"});
                              }) ||
          GEOSCovers_r(ctx(), lake.shape, g) != 1)
        return true;
      lake.rows.push_back(o);
    }
    return false;
  });
  std::sort(small.begin(), small.end(), [](const Basin &a, const Basin &b) {
    return std::tie(a.size, a.box) < std::tie(b.size, b.box);
  });
  // Spread fractional quotas over the quarter-degree grid. Rounding to
  // nearest in every cell would remove every singleton at 65 percent.
  const auto x = std::lround((cell[0] + 180) * 4);
  const auto y = std::lround((cell[1] + 90) * 4);
  const auto phase = (x * 37 + y * 61 + 50) % 100;
  // Always fill tiny disconnected ponds, even near larger water. Only
  // apply the fractional quota to the remaining distant lakes.
  size_t tiny = std::count_if(small.begin(), small.end(),
                              [&](const Basin &b) { return b.size < minimum; });
  auto count = tiny + ((small.size() - tiny) * percent + phase) / 100;
  add(stats, "isolatedLakeCandidates", small.size());
  add(stats, "isolatedLakesRemoved", count);
  if (!count)
    return;
  vector<Geo> fill;
  set<Object *> rejected;
  for (size_t i = 0; i < count; i++) {
    fill.push_back(clone(small[i].shape));
    rejected.insert(small[i].rows.begin(), small[i].rows.end());
  }
  for (auto *o : rejected) {
    o->roles.clear();
    add(stats, "candidates");
    add(stats["rejections"], "isolated-lake");
  }
  std::erase_if(waters, [&](Object *o) { return rejected.contains(o); });
  auto patches = dissolve(std::move(fill));
  // Precision noding can collapse a narrow spit to a line. GEOSBoundary
  // requires the polygonal shore, even when the fill produces a collection.
  land = surface(take(GEOSUnionPrec_r(ctx(), land.get(), patches.get(), 1e-7)));
  wet = surface(minus(wet.get(), patches.get()));
}
// A channel network that reaches neither open water nor the edge of the
// window ends inland, so it cannot take a boat to the sea. Open water is a
// part of the wet surface at least the size of the largest isolated lake,
// or one that runs out of the window. Channels join where they come within
// a few metres, and through any water they touch. Drop a network only when
// every cell it crosses sees all of it, so neighbouring cells agree.
void trimIsolatedChannels(vector<Object *> &objects, Raw wet, Box cell,
                          Box window, double context, J &stats) {
  const double maximum =
      policy.at("isolatedLakes").at("maxAreaMetres2").get<double>();
  // Reach at least the join distance in every direction. A degree of
  // longitude shrinks towards the poles, so the reach east and west follows
  // the poleward edge of the feature itself. Every cell then joins the same
  // features.
  const double ty =
      policy.at("isolatedChannels").at("joinMetres").get<double>() / 111320;
  auto across = [&](const Box &b) {
    return ty / std::max(.05, std::cos(std::max(std::abs(b[1]),
                                                std::abs(b[3])) *
                                       .017453292519943));
  };
  constexpr double edge = 1e-7;
  auto beyond = [&](const Box &b, const Box &w) {
    return b[0] <= w[0] + edge || b[1] <= w[1] + edge || b[2] >= w[2] - edge ||
           b[3] >= w[3] - edge;
  };
  struct Node {
    Raw g;
    Box box;
    bool open;
    Object *o;
  };
  vector<Node> nodes;
  for (auto *o : objects) {
    auto &t = o->tags;
    // Fairways and tidal channels lead to the sea.
    bool lead = one(str(t, "waterway"), {"fairway", "tidal_channel"}) ||
                str(t, "seamark:type") == "fairway";
    if (!lead && !channel(*o))
      continue;
    auto b = extent(o->geometry.get());
    nodes.push_back({o->geometry.get(), b, lead || beyond(b, window),
                     channel(*o) ? o : nullptr});
  }
  if (std::ranges::none_of(nodes, [](auto &n) { return n.o; }))
    return;
  const size_t lines = nodes.size();
  each(wet, [&](Raw part) {
    if (dim(part) != 2)
      return;
    auto b = extent(part);
    double size = area(part) * 111320. * 111320. *
                  std::cos((b[1] + b[3]) * .008726646259971648);
    nodes.push_back({part, b, size >= maximum || beyond(b, window), nullptr});
  });
  vector<size_t> parent(nodes.size());
  vector<char> open(nodes.size());
  for (size_t i = 0; i < nodes.size(); ++i)
    parent[i] = i, open[i] = nodes[i].open;
  auto root = [&](size_t i) {
    while (parent[i] != i)
      i = parent[i] = parent[parent[i]];
    return i;
  };
  GEOSSTRtree *tree = GEOSSTRtree_create_r(ctx(), 10);
  for (size_t i = 0; i < nodes.size(); ++i)
    GEOSSTRtree_insert_r(ctx(), tree, nodes[i].g,
                         reinterpret_cast<void *>(i + 1));
  vector<std::unique_ptr<Prepared>> prepared(nodes.size());
  for (size_t i = 0; i < lines; ++i) {
    vector<size_t> near;
    const double tx = across(nodes[i].box), touch = std::max(tx, ty);
    auto probe = rect(pad(nodes[i].box, tx, ty));
    GEOSSTRtree_query_r(
        ctx(), tree, probe.get(),
        [](void *item, void *out) {
          static_cast<vector<size_t> *>(out)->push_back(
              reinterpret_cast<size_t>(item) - 1);
        },
        &near);
    for (auto j : near) {
      auto a = root(i), b = root(j);
      if (a == b || (open[a] && open[b]))
        continue;
      if (!prepared[j])
        prepared[j] = std::make_unique<Prepared>(nodes[j].g);
      if (!prepared[j]->within(nodes[i].g, touch))
        continue;
      parent[b] = a;
      open[a] |= open[b];
    }
  }
  GEOSSTRtree_destroy_r(ctx(), tree);
  map<size_t, Box> extents;
  for (size_t i = 0; i < nodes.size(); ++i) {
    auto r = root(i);
    if (open[r])
      continue;
    auto [it, fresh] = extents.try_emplace(r, nodes[i].box);
    auto &e = it->second;
    e = {std::min(e[0], nodes[i].box[0]), std::min(e[1], nodes[i].box[1]),
         std::max(e[2], nodes[i].box[2]), std::max(e[3], nodes[i].box[3])};
  }
  // Every cell whose padded window meets the network must hold all of it,
  // with the reach of a join around it.
  double sx = cell[2] - cell[0], sy = cell[3] - cell[1];
  auto seen = [&](Box b) {
    b = pad(b, across(b), ty);
    for (int i = std::floor((b[0] - context - cell[0]) / sx);
         i <= std::floor((b[2] + context - cell[0]) / sx); ++i)
      for (int j = std::floor((b[1] - context - cell[1]) / sy);
           j <= std::floor((b[3] + context - cell[1]) / sy); ++j) {
        Box w = pad({cell[0] + i * sx, cell[1] + j * sy,
                     cell[0] + (i + 1) * sx, cell[1] + (j + 1) * sy},
                    context, context);
        if (w[0] < b[2] && w[2] > b[0] && w[1] < b[3] && w[3] > b[1] &&
            beyond(b, w))
          return false;
      }
    return true;
  };
  for (size_t i = 0; i < lines; ++i) {
    auto *o = nodes[i].o;
    if (!o || open[root(i)] || !seen(extents.at(root(i))))
      continue;
    std::erase_if(o->roles,
                  [](auto &r) { return one(r.kind, {"River", "Canal"}); });
    o->riverScale = -2;
    add(stats, "isolatedWaterways");
    if (o->roles.empty()) {
      add(stats, "candidates");
      add(stats["rejections"], "isolated-waterway");
    }
  }
}
} // namespace chart
