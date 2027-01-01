// Copyright (c) 2026 Mikhail Grushinskiy
#include "index.hpp"
#include "frame.hpp"
#include <osea/index.hpp>
#include <unordered_map>
#include <zstd.h>

namespace chart {
namespace {
using osea::Point;
using osea::vocabulary::Class;
constexpr int32_t grid = 10, rim = 150000000, cellRim = 2500000;
constexpr double tolerance = 300; // 3e-5 degree, about three metres

int32_t onto(int32_t v) { return int32_t(std::floor((v + grid / 2) / double(grid))) * grid; }
Point onto(Point p) { return {onto(p.lonE7), onto(p.latE7)}; }

struct Writer {
  map<unsigned, Bytes> columns;
  vector<string> strings;
  map<string, unsigned> known;
  void number(unsigned id, uint64_t n) {
    auto &out = columns[id];
    for (; n >= 128; n >>= 7) out.push_back(uint8_t(n) | 128);
    out.push_back(uint8_t(n));
  }
  void delta(unsigned id, int64_t n) { number(id, n < 0 ? uint64_t(-(n + 1)) * 2 + 1 : uint64_t(n) * 2); }
  unsigned text(const string &s) {
    auto [it, fresh] = known.emplace(s, unsigned(strings.size()));
    if (fresh) strings.push_back(s);
    return it->second;
  }
  void type(unsigned id, const string &name) {
    const auto code = osea::vocabulary::lookup<osea::vocabulary::classNames>(name);
    number(id, uint16_t(code));
    if (code == Class::Literal) number(id, text(name));
  }
  // The header names the square, then one Zstandard frame holds the columns.
  Bytes file(unsigned kind, Box region) {
    for (auto &s : strings) {
      number(1, s.size());
      columns[1].insert(columns[1].end(), s.begin(), s.end());
    }
    Bytes raw;
    auto add = [&](uint64_t n) {
      for (; n >= 128; n >>= 7) raw.push_back(uint8_t(n) | 128);
      raw.push_back(uint8_t(n));
    };
    for (auto &[id, body] : columns) {
      if (body.empty()) continue;
      add(id << 1 | 1);
      add(body.size());
      raw.insert(raw.end(), body.begin(), body.end());
    }
    std::unique_ptr<ZSTD_CCtx, decltype(&ZSTD_freeCCtx)> zstd(ZSTD_createCCtx(), ZSTD_freeCCtx);
    ZSTD_CCtx_setParameter(zstd.get(), ZSTD_c_compressionLevel, 19);
    ZSTD_CCtx_setParameter(zstd.get(), ZSTD_c_checksumFlag, 1);
    Bytes packed(ZSTD_compressBound(raw.size()));
    const auto size = ZSTD_compress2(zstd.get(), packed.data(), packed.size(), raw.data(), raw.size());
    check(!ZSTD_isError(size), "cannot compress index");
    Bytes out{'O', 'S', 'E', 'I', 7, 0, uint8_t(kind), 0};
    for (uint32_t n : {uint32_t(e7(region[0])), uint32_t(e7(region[1])), uint32_t(raw.size())})
      for (int i = 0; i < 4; ++i) out.push_back(uint8_t(n >> 8 * i));
    out.insert(out.end(), packed.begin(), packed.begin() + size);
    return out;
  }
};

vector<string> namesOf(const osea::Feature &f) {
  vector<string> names;
  auto put = [&](string s) {
    const auto a = s.find_first_not_of(' '), b = s.find_last_not_of(' ');
    if (a == s.npos || s.size() > 200) return;
    s = s.substr(a, b - a + 1);
    if (names.size() < 8 && std::ranges::find(names, s) == names.end()) names.push_back(s);
  };
  for (auto key : {"name", "seamark:name", "lock_name", "bridge:name", "name:en", "int_name", "official_name",
                   "short_name", "loc_name", "alt_name", "old_name"}) {
    const auto it = f.source.find(key);
    if (it == f.source.end() || !it->is_string()) continue;
    const auto &all = it->get_ref<const string &>();
    for (size_t i = 0; i <= all.size();) {
      const auto end = std::min(all.find(';', i), all.size());
      put(all.substr(i, end - i));
      i = end + 1;
    }
  }
  return names;
}
// One object can own several symbols. Equipment is the poorest description.
std::optional<unsigned> rankOf(const osea::Feature &f) {
  if (one(f.type, {"Road", "Railway", "Runway", "Building", "Vegetation", "Coastline", "SlopeTopline", "Tunnel"}))
    return {};
  if (one(f.type, {"FogSignal", "RadarTransponderBeacon", "RadarReflector", "Topmark", "Daymark", "Retroreflector",
                   "RadioStation", "SignalStationTraffic", "SignalStationWarning", "SmallCraftFacility"}))
    return 2;
  return f.type.starts_with("Light") ? 1 : 0;
}
bool waterway(const string &type) {
  return one(type, {"River", "Canal", "Tideway", "Fairway", "LockBasin", "NavigationLine", "RecommendedTrack",
                    "RecommendedRouteCentreline"});
}
unsigned centimetres(const J &t, std::initializer_list<const char *> keys) {
  unsigned least = 0;
  for (auto key : keys)
    if (auto n = tagMetres(str(t, key)); n && *n > 0 && *n < 1000)
      least = least ? std::min(least, unsigned(std::lround(*n * 100))) : unsigned(std::lround(*n * 100));
  return least;
}
unsigned lower(unsigned a, unsigned b) { return a && b ? std::min(a, b) : a + b; }
// A limit for boats replaces the general one of the same object.
unsigned vesselLimit(const J &t, std::initializer_list<const char *> boats, std::initializer_list<const char *> general) {
  const auto n = centimetres(t, boats);
  return n ? n : centimetres(t, general);
}

double cross(Point o, Point a, Point b) {
  return (double(a.lonE7) - o.lonE7) * (double(b.latE7) - o.latE7) -
         (double(a.latE7) - o.latE7) * (double(b.lonE7) - o.lonE7);
}
bool crosses(Point a, Point b, Point c, Point d) {
  return cross(a, b, c) * cross(a, b, d) <= 0 && cross(c, d, a) * cross(c, d, b) <= 0 &&
         std::max(a.lonE7, b.lonE7) >= std::min(c.lonE7, d.lonE7) && std::max(c.lonE7, d.lonE7) >= std::min(a.lonE7, b.lonE7) &&
         std::max(a.latE7, b.latE7) >= std::min(c.latE7, d.latE7) && std::max(c.latE7, d.latE7) >= std::min(a.latE7, b.latE7);
}
double away(Point p, Point a, Point b) {
  const double narrow = std::cos(p.latE7 / 1e7 * std::numbers::pi / 180);
  const double dx = (double(b.lonE7) - a.lonE7) * narrow, dy = double(b.latE7) - a.latE7;
  const double px = (double(p.lonE7) - a.lonE7) * narrow, py = double(p.latE7) - a.latE7;
  const double t = dx || dy ? std::clamp((px * dx + py * dy) / (dx * dx + dy * dy), 0., 1.) : 0;
  return std::hypot(px - t * dx, py - t * dy);
}
void thin(const vector<Point> &in, size_t a, size_t b, vector<Point> &out) {
  double worst = 0;
  size_t at = a;
  for (size_t i = a + 1; i < b; ++i)
    if (const auto d = away(in[i], in[a], in[b]); d > worst) worst = d, at = i;
  if (worst > tolerance) {
    thin(in, a, at, out);
    out.push_back(in[at]);
    thin(in, at, b, out);
  }
}

using NameRow = pair<const string *, const SquareIndex::Named *>;
Bytes nameFile(std::span<const NameRow> rows, Box region) {
  enum { Counts = 2, Names, Classes, X, Y, Scales, Kinds, Numbers };
  Writer w;
  int64_t expected = 0;
  std::array<int64_t, 3> ids{};
  Point last{e7(region[0]), e7(region[1])};
  for (const auto &[object, n] : rows) {
    w.number(Counts, n->names.size());
    for (const auto &name : n->names) {
      const int64_t i = w.text(name);
      w.delta(Names, i - expected);
      expected = i + 1;
    }
    w.type(Classes, n->type);
    w.delta(X, (n->position.lonE7 - last.lonE7) / grid);
    w.delta(Y, (n->position.latE7 - last.latE7) / grid);
    last = n->position;
    w.number(Scales, n->scale);
    const auto kind = string("nwr").find(object->front());
    int64_t number = 0;
    const auto digits = std::from_chars(object->data() + 1, object->data() + object->size(), number);
    if (kind == string::npos || digits.ec != std::errc{} || digits.ptr != object->data() + object->size()) {
      w.number(Kinds, 3);
      continue;
    }
    w.number(Kinds, kind);
    w.delta(Numbers, number - ids[kind]);
    ids[kind] = number;
  }
  return w.file(1, region);
}

void writeNames(const map<string, SquareIndex::Named> &named, Box region, const auto &put) {
  vector<NameRow> rows;
  // A long river has hundreds of parts with one name, and a bridge can have a
  // node for every span. Keep the most prominent within half a degree or a
  // kilometre. Places that share a name further apart stay separate results.
  for (const auto &[object, n] : named)
    if (n.owned) rows.push_back({&object, &n});
  std::ranges::stable_sort(rows, std::greater{}, [](const NameRow &r) { return r.second->scale; });
  map<pair<string, string>, vector<Point>> seen;
  std::erase_if(rows, [&](const NameRow &r) {
    const auto &n = *r.second;
    const int reach = waterway(n.type) ? 5000000 : 100000;
    auto &others = seen[{n.type, n.names.front()}];
    if (std::ranges::any_of(others, [&](Point p) {
          return std::abs(p.lonE7 - n.position.lonE7) < reach && std::abs(p.latE7 - n.position.latE7) < reach;
        }))
      return true;
    others.push_back(n.position);
    return false;
  });
  auto place = [](const NameRow &r) {
    return std::tuple(r.second->position.lonE7 / cellRim, r.second->position.latE7 / cellRim, r.second->type, *r.first);
  };
  std::ranges::sort(rows, {}, place);

  // Deduplicate across the whole square before partitioning. Charge a
  // conservative 128 bytes per Place and 40 per string (pool entry and
  // reference), even for shared strings. This bounds both decoded bytes
  // and item count independently of the build host's standard library.
  constexpr size_t limit = osea::Limits{}.surfaceBytes;
  size_t start = 0, used = 0;
  for (size_t i = 0; i < rows.size(); ++i) {
    const auto &n = *rows[i].second;
    size_t cost = 128 + 40 + n.type.size();
    for (const auto &name : n.names) cost += 40 + name.size();
    check(cost <= limit, "oversize place in name index");
    if (used + cost > limit) {
      put("names", nameFile(std::span(rows).subspan(start, i - start), region));
      start = i;
      used = 0;
    }
    used += cost;
  }
  if (start < rows.size()) put("names", nameFile(std::span(rows).subspan(start), region));
}

struct Network {
  using Way = SquareIndex::Way;
  vector<Way> ways;
  using Key = pair<int32_t, int32_t>;
  static Key key(Point p) { return {p.lonE7, p.latE7}; }
  map<Key, vector<unsigned>> links;

  explicit Network(vector<Way> input) {
    // Several objects can describe the same water. Join what they say.
    map<pair<Key, Key>, Way> unique;
    for (auto &w : input) {
      w.a = onto(w.a);
      w.b = onto(w.b);
      if (w.a == w.b) continue;
      if (key(w.b) < key(w.a)) std::swap(w.a, w.b);
      auto [it, fresh] = unique.try_emplace({key(w.a), key(w.b)}, w);
      if (fresh) continue;
      auto &old = it->second;
      auto weight = [](const Way &x) { return std::tuple(x.type != "LockBasin", !x.name.empty(), x.type, x.name); };
      if (weight(old) < weight(w)) old.type = w.type, old.name = w.name;
      old.flags |= w.flags;
      for (size_t i = 0; i < 4; ++i) old.limits[i] = lower(old.limits[i], w.limits[i]);
    }
    for (auto &[ends, w] : unique) ways.push_back(std::move(w));
    connect();
    weld();
  }
  void connect() {
    links.clear();
    for (unsigned i = 0; i < ways.size(); ++i) {
      links[key(ways[i].a)].push_back(i);
      links[key(ways[i].b)].push_back(i);
    }
  }
  // Two working cells can round the crossing of their common edge apart.
  void weld() {
    map<Key, Point> moved;
    map<std::tuple<bool, int32_t, int32_t>, Point> loose;
    for (const auto &[at, touching] : links) {
      if (touching.size() != 1) continue;
      for (bool vertical : {true, false}) {
        const auto fixed = vertical ? at.first : at.second, along = vertical ? at.second : at.first;
        if (fixed % cellRim) continue;
        const auto it = loose.lower_bound({vertical, fixed, along - 3 * grid});
        if (it != loose.end() && std::get<0>(it->first) == vertical && std::get<1>(it->first) == fixed &&
            std::get<2>(it->first) <= along + 3 * grid && !moved.contains(key(it->second)))
          moved[at] = it->second;
        else
          loose[{vertical, fixed, along}] = {at.first, at.second};
      }
    }
    if (moved.empty()) return;
    for (auto &w : ways)
      for (auto p : {&w.a, &w.b})
        if (auto it = moved.find(key(*p)); it != moved.end()) *p = it->second;
    std::erase_if(ways, [](const Way &w) { return w.a == w.b; });
    connect();
  }
  void restrict(const vector<SquareIndex::Obstacle> &obstacles) {
    constexpr int32_t bin = 100000;
    map<pair<int, int>, vector<unsigned>> near;
    auto bins = [&](Point a, Point b, int32_t margin, auto f) {
      for (int x = (std::min(a.lonE7, b.lonE7) - margin) / bin - 1; x <= (std::max(a.lonE7, b.lonE7) + margin) / bin; ++x)
        for (int y = (std::min(a.latE7, b.latE7) - margin) / bin - 1; y <= (std::max(a.latE7, b.latE7) + margin) / bin; ++y)
          f(pair(x, y));
    };
    for (unsigned i = 0; i < ways.size(); ++i)
      bins(ways[i].a, ways[i].b, 0, [&](auto b) { near[b].push_back(i); });
    for (const auto &o : obstacles)
      for (const auto &path : o.geometry) {
        if (path.kind == osea::Path::point) {
          // A bridge drawn as one node may stand beside the centre line.
          for (auto p : path.points) {
            std::optional<pair<double, unsigned>> best;
            bins(p, p, 6000, [&](auto b) {
              if (auto it = near.find(b); it != near.end())
                for (auto i : it->second)
                  if (const auto d = away(p, ways[i].a, ways[i].b); d < 5400 && (!best || d < best->first)) best = {d, i};
            });
            if (best) ways[best->second].limits[2] = lower(ways[best->second].limits[2], o.height);
          }
          continue;
        }
        for (size_t k = 1; k < path.points.size(); ++k)
          bins(path.points[k - 1], path.points[k], 0, [&](auto b) {
            if (auto it = near.find(b); it != near.end())
              for (auto i : it->second)
                if (crosses(path.points[k - 1], path.points[k], ways[i].a, ways[i].b))
                  ways[i].limits[2] = lower(ways[i].limits[2], o.height);
          });
      }
  }
  Bytes file(Box region) {
    enum { NodeX = 2, NodeY, Traits, From, To, EdgeTraits, Sizes, X, Y };
    auto same = [&](unsigned a, unsigned b) {
      const auto &x = ways[a], &y = ways[b];
      return x.type == y.type && x.name == y.name && x.flags == y.flags && x.limits == y.limits;
    };
    map<Key, unsigned> nodes;
    for (const auto &[at, touching] : links)
      if (touching.size() != 2 || !same(touching[0], touching[1]) || at.first % rim == 0 || at.second % rim == 0)
        nodes.emplace(at, 0);
    vector<bool> used(ways.size());
    struct Edge {
      Key from, to;
      vector<Point> inner;
      unsigned way;
    };
    vector<Edge> edges;
    auto trace = [&](Key start) {
      for (auto first : links.at(start)) {
        if (used[first]) continue;
        vector<Point> line{{start.first, start.second}};
        for (auto i = first;;) {
          used[i] = true;
          const auto next = ways[i].a == line.back() ? ways[i].b : ways[i].a;
          line.push_back(next);
          if (nodes.contains(key(next))) break;
          const auto &pair = links.at(key(next));
          i = pair[0] == i ? pair[1] : pair[0];
        }
        Edge e{start, key(line.back()), {}, first};
        thin(line, 0, line.size() - 1, e.inner);
        // A closed line has no length between its ends. Keep it as traced.
        if (e.from == e.to && e.inner.empty()) e.inner.assign(line.begin() + 1, line.end() - 1);
        edges.push_back(std::move(e));
      }
    };
    const auto corners = nodes;
    for (const auto &[at, _] : corners) trace(at);
    // Rings without a junction start at their first corner.
    for (unsigned i = 0; i < ways.size(); ++i)
      if (!used[i]) {
        nodes.emplace(key(ways[i].a), 0);
        trace(key(ways[i].a));
      }
    Writer w;
    Point last{e7(region[0]), e7(region[1])};
    unsigned count = 0;
    for (auto &[at, number] : nodes) {
      number = count++;
      w.delta(NodeX, (at.first - last.lonE7) / grid);
      w.delta(NodeY, (at.second - last.latE7) / grid);
      last = {at.first, at.second};
    }
    std::ranges::stable_sort(edges, {}, [&](const Edge &e) { return pair(nodes.at(e.from), nodes.at(e.to)); });
    map<std::tuple<string, string, unsigned, std::array<unsigned, 4>>, unsigned> traits;
    int64_t from = 0;
    for (const auto &e : edges) {
      const auto &way = ways[e.way];
      auto [it, fresh] = traits.emplace(std::tuple(way.type, way.name, way.flags, way.limits), unsigned(traits.size()));
      if (fresh) {
        w.type(Traits, way.type);
        w.number(Traits, way.name.empty() ? 0 : w.text(way.name) + 1);
        w.number(Traits, way.flags);
        for (auto limit : way.limits) w.number(Traits, limit);
      }
      const int64_t a = nodes.at(e.from), b = nodes.at(e.to);
      w.delta(From, a - from);
      w.delta(To, b - a);
      from = a;
      w.number(EdgeTraits, it->second);
      w.number(Sizes, e.inner.size());
      Point at{e.from.first, e.from.second};
      for (auto p : e.inner) {
        w.delta(X, (p.lonE7 - at.lonE7) / grid);
        w.delta(Y, (p.latE7 - at.latE7) / grid);
        at = p;
      }
    }
    return edges.empty() ? Bytes{} : w.file(2, region);
  }
};
} // namespace

void SquareIndex::collect(const vector<osea::Feature> &rows, unsigned band, unsigned scale) {
  // Coastal repeats objects of the working cells that Harbor also draws.
  if (band == 3) return;
  for (const auto &f : rows) {
    if (f.geometry.empty()) continue;
    // Several rows can describe one OSM object. Reference data has whole ids.
    const auto slash = f.id.find('/');
    const auto object = slash > 1 && slash != f.id.npos && string("nwr").find(f.id[0]) != string::npos &&
                                std::isdigit(static_cast<unsigned char>(f.id[1])) ? f.id.substr(0, slash) : f.id;
    if (const auto rank = rankOf(f))
      if (auto names = namesOf(f); !names.empty()) {
        const auto &line = f.geometry.front().points;
        SquareIndex one;
        one.named[object] = {std::move(names), f.type, onto(f.anchor.value_or(line[line.size() / 2])),
                             f.attributes.value("scaleMinimum", scale), *rank, f.ownsSymbol};
        merge(std::move(one));
      }
    if (band != 4) continue;
    const auto &t = f.source;
    if (waterway(f.type)) {
      Way w;
      w.type = f.type;
      if (auto names = namesOf(f); !names.empty()) w.name = names.front();
      if (f.type == "LockBasin" || str(t, "lock") == "yes") w.flags |= 1;
      if (str(t, "boat") == "no" || str(t, "disused") == "yes") w.flags |= 2;
      w.limits = {centimetres(t, {"maxdraught", "maxdraft", "seamark:fairway:minimum_depth", "seamark:recommended_track:minimum_depth"}),
                  lower(vesselLimit(t, {"maxbeam", "maxwidth:boat"}, {"maxwidth"}), centimetres(t, {"lock:width"})),
                  vesselLimit(t, {"maxheight:marine", "maxheight:boat"}, {"maxheight"}),
                  lower(vesselLimit(t, {"maxlength:boat"}, {"maxlength"}), centimetres(t, {"lock:length"}))};
      for (const auto &path : f.geometry)
        if (path.kind == osea::Path::line)
          for (size_t i = 1; i < path.points.size(); ++i) {
            w.a = path.points[i - 1];
            w.b = path.points[i];
            ways.push_back(w);
          }
    }
    for (auto key : {"verticalClearanceFixed", "verticalClearanceSafe", "verticalClearanceOpen"})
      if (const auto it = f.attributes.find(key); it != f.attributes.end() && it->is_object())
        if (const auto v = it->find("verticalClearanceValue"); v != it->end() && v->is_number() && *v > 0 && *v < 1000)
          obstacles.push_back({f.geometry, unsigned(std::lround(v->get<double>() * 100))});
  }
}
void SquareIndex::merge(SquareIndex &&other) {
  for (auto &[object, n] : other.named) {
    auto [it, fresh] = named.try_emplace(object, n);
    if (fresh) continue;
    auto &old = it->second;
    old.scale = std::max(old.scale, n.scale);
    if (n.rank < old.rank) old.rank = n.rank, old.type = std::move(n.type);
    // Harbor charts come last and know the exact position. A line crosses
    // many charts, and only the one with its symbol says where it is.
    if (n.owned) old.position = n.position, old.names = std::move(n.names), old.owned = true;
  }
  std::ranges::move(other.ways, std::back_inserter(ways));
  std::ranges::move(other.obstacles, std::back_inserter(obstacles));
}
void SquareIndex::write(J &manifest, const File &out, Box region) {
  auto put = [&](const char *kind, const Bytes &data) {
    if (data.empty()) return;
    const auto digest = hash(data), name = digest + "." + kind, square = osea::packSquare(region);
    save(out / name, data);
    manifest["assets"][name] = {{"kind", kind}, {"square", square}, {"sha256", digest}, {"bytes", data.size()},
                                {"url", str(manifest.at("releases"), "charts") + square + "/" + name}};
  };
  writeNames(named, region, put);
  Network network(std::move(ways));
  network.restrict(obstacles);
  put("waterways", network.file(region));
}
} // namespace chart
