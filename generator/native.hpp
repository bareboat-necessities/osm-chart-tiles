// Copyright (c) 2026 Mikhail Grushinskiy
#pragma once
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <ranges>
#include <filesystem>
#include <fstream>
#include <functional>
#include <geos_c.h>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include "source.hpp"
#include <set>
#include <span>
#include <sstream>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
using namespace std::string_literals;
namespace chart {
using std::map;
using std::pair;
using std::set;
using std::string;
using std::vector;
namespace fs = std::filesystem;
using File = fs::path;
using J = osea::Json;
using Bytes = vector<uint8_t>;
using Box = osea::Bounds;
using XY = std::array<double, 2>;
using Clock = std::chrono::steady_clock;
inline double seconds(Clock::time_point start) {
  return std::chrono::duration<double>(Clock::now() - start).count();
}
inline void check(bool ok, const string &error) {
  if (!ok)
    throw std::runtime_error(error);
}
inline J readJson(const File &file) {
  std::ifstream f(file);
  check(f.good(), "cannot read " + file.string());
  return J::parse(f);
}
inline string serial(const J &value) { return value.dump() + "\n"; }
inline void save(const File &path, const auto &data) {
  auto temp = path.string() + ".part";
  std::ofstream f(temp, std::ios::binary);
  f.write(reinterpret_cast<const char *>(data.data()), data.size());
  f.close();
  check(bool(f), "write failed: " + temp);
  fs::rename(temp, path);
}
inline const string &str(const J &obj, const string &key) {
  static const string empty;
  auto i = obj.find(key);
  return i == obj.end() || !i->is_string() ? empty
                                           : i->get_ref<const string &>();
}
inline bool one(const string &s, std::initializer_list<std::string_view> vals) {
  return std::find(vals.begin(), vals.end(), s) != vals.end();
}
inline int e7(double v) { return std::lround(v * 1e7); }
inline string tileId(const Box &b) {
  return std::to_string(e7(b[0])) + "_" + std::to_string(e7(b[1]));
}
inline Box bounds(int x, int y) {
  return {x * .25, y * .25, (x + 1) * .25, (y + 1) * .25};
}
inline Box pad(Box b, double x, double y) {
  return {std::max(-180., b[0] - x), std::max(-90., b[1] - y),
          std::min(180., b[2] + x), std::min(90., b[3] + y)};
}
inline bool touches(Box a, Box b) {
  return a[0] <= b[2] && a[1] <= b[3] && a[2] >= b[0] && a[3] >= b[1];
}
inline bool owns(Box b, XY p) {
  return b[0] <= p[0] && p[0] < b[2] && b[1] <= p[1] && p[1] < b[3];
}
inline void expand(Box &b, Box a) {
  for (int i = 0; i < 2; i++) {
    b[i] = std::min(b[i], a[i]);
    b[i + 2] = std::max(b[i + 2], a[i + 2]);
  }
}
inline void add(J &obj, const string &key, int64_t n = 1) {
  auto &v = obj[key];
  if (v.is_null())
    v = 0;
  v = v.get<int64_t>() + n;
}
extern J policy, bindings;
extern File config;
string sha(const void *, size_t);
inline string hash(const auto &b) { return sha(b.data(), b.size()); }
string digest(const File &);
Bytes compress(std::span<const uint8_t>, int);
using Raw = const GEOSGeometry *;
GEOSContextHandle_t ctx();
struct Prepared {
  const GEOSPreparedGeometry *g;
  explicit Prepared(Raw shape) : g(GEOSPrepare_r(ctx(), shape)) {
    check(g, "prepare");
  }
  Prepared(const Prepared &) = delete;
  Prepared &operator=(const Prepared &) = delete;
  ~Prepared() { GEOSPreparedGeom_destroy_r(ctx(), g); }
  bool hits(Raw shape) const {
    auto v = GEOSPreparedIntersects_r(ctx(), g, shape);
    check(v != 2, "intersects");
    return v;
  }
  bool within(Raw shape, double metres) const {
    auto v = GEOSPreparedDistanceWithin_r(ctx(), g, shape, metres);
    check(v != 2, "shoreline distance");
    return v;
  }
};

struct Dispose {
  void operator()(GEOSGeometry *g) const { GEOSGeom_destroy_r(ctx(), g); }
};
using Geo = std::unique_ptr<GEOSGeometry, Dispose>;
Geo take(GEOSGeometry *);
inline Geo clone(Raw g) { return take(GEOSGeom_clone_r(ctx(), g)); }
inline Geo rect(Box b) {
  return take(GEOSGeom_createRectangle_r(ctx(), b[0], b[1], b[2], b[3]));
}
inline int type(Raw g) { return GEOSGeomTypeId_r(ctx(), g); }
inline int dim(Raw g) { return GEOSGeom_getDimensions_r(ctx(), g); }
inline bool empty(Raw g) { return GEOSisEmpty_r(ctx(), g) == 1; }
inline bool valid(Raw g) { return GEOSisValid_r(ctx(), g) == 1; }
inline bool intersects(Raw g, Raw other) {
  auto r = GEOSIntersects_r(ctx(), g, other);
  check(r != 2, "geometry intersection predicate");
  return r;
}
inline Geo boundary(Raw g) { return take(GEOSBoundary_r(ctx(), g)); }
inline Geo clip(Raw g, Raw box) {
  return take(GEOSIntersectionPrec_r(ctx(), g, box, 1e-7));
}
inline Geo minus(Raw g, Raw mask) {
  return take(GEOSDifferencePrec_r(ctx(), g, mask, 1e-7));
}
inline double area(Raw g) {
  double x;
  check(GEOSArea_r(ctx(), g, &x), "geometry area");
  return x;
}
inline Box extent(Raw g) {
  Box b;
  check(GEOSGeom_getExtent_r(ctx(), g, &b[0], &b[1], &b[2], &b[3]),
        "empty extent");
  return b;
}
inline void each(Raw g, const auto &f) {
  if (empty(g))
    return;
  if (type(g) < GEOS_MULTIPOINT)
    f(g);
  else
    for (int i = 0; i < GEOSGetNumGeometries_r(ctx(), g); i++)
      each(GEOSGetGeometryN_r(ctx(), g, i), f);
}
Geo collect(vector<Geo> &&, int kind = GEOS_GEOMETRYCOLLECTION);
Geo dissolve(vector<Geo> &&);
Geo polygonal(Raw);
Geo surface(Geo);
Geo line(const vector<XY> &, bool closed = false);
Geo polygon(const vector<XY> &);
XY anchor(Raw);
Bytes wkb(Raw);
Geo fromWkb(const Bytes &);
struct Role {
  string kind;
  double near = 0; // metres, negative requires water intersection,
                   // -3 a substantial share of it, -4 a boat landing nearby
  bool inferred = false; // structure implied by its equipment alone
};
using Roles = vector<Role>;
struct Object {
  string key;
  J tags, origin;
  Geo geometry;
  Roles roles;
  XY xy{};
  Box box{};
  double reach = 0, fullArea = 0;
  int density = 0, rank = 0, approach = 0;
  int lakeScale = 0;
  int riverScale = 0; // -1 explicit boating evidence, -2 minor bank
  const Object *twin = nullptr; // another mapping of the same lighthouse
};
struct Component {
  string kind, part;
  J attrs = J::object(), links = J::array();
  int scale = 0;
  bool waterfront = false;
  vector<string> inferred; // attributes derived rather than tagged
};
struct Feature {
  const Object *source;
  Component component;
  string id;
  bool primary;
};
using Objects = map<string, Object>;
bool water(const J &);
bool regionB(const J &, XY);
bool loneLateralLight(const Object &);
bool lighthouse(const J &);
bool supportsLight(const J &);
bool ownLight(const J &, const J &);
J names(const J &);
bool bareLight(const Object &);
bool structure(const string &);
std::optional<double> tagMetres(const string &);
void selectLakes(vector<Object *> &, vector<Object *> &, Box, J &);
void trimIsolatedLakes(Geo &, Geo &, const vector<Object *> &,
                       vector<Object *> &, Box, Box, double, J &);
void trimIsolatedChannels(vector<Object *> &, Raw, Box, Box, double, J &);
inline bool marineRoadKey(const string &k) {
  return k.starts_with("seamark:") || k.starts_with("ref:") ||
         k.starts_with("bridge:") || k.starts_with("harbour:") ||
         k.starts_with("boat:") || k.starts_with("motorboat:") ||
         k.starts_with("maxheight:marine") ||
         one(k, {"ref", "bridge", "tunnel", "ford", "port", "harbour", "access:boat",
                 "ferry", "boat", "motorboat", "ship", "sailboat", "CEMT", "maritime"});
}
inline bool protectedRoad(const J &t) {
  return std::ranges::any_of(t.items(), [](const auto &e) {
    return marineRoadKey(e.key());
  });
}
bool discoveryChannel(const J &, Raw);
bool networkCandidate(const J &);
bool boatEvidence(const J &);
Geo metres(Raw, XY);
void selectWaterways(vector<Object*> &, XY, J &);
int roadClass(std::string_view);
bool island(const J &);
bool hasFeatureName(const J &);
Roles classify(const J &);
bool ashore(const string &kind);
bool landing(const J &);
string maritimeLimit(const J &);
bool lineOnly(const J &);
// Objects that S-101 charts at a point, whatever outline the source has.
bool pointOnly(const Object &);
void visibility(vector<Object *> &, Box);
vector<Feature> translate(const Object &, J &);
J report();
using Cell = std::array<int, 2>;
using Sink = std::function<void(const string &, const J &, const J &, Raw)>;
J ingest(const vector<File> &, int, int, const Sink &, bool,
         const vector<Box> &, std::ostream * = nullptr);
std::set<uint64_t> connectedWaterways(const File &);
void route(const J &, string, const File &, const File &);
Objects load(const File &, const J &, Cell, const J &, J * = nullptr);
struct Basemap;
std::shared_ptr<Basemap> basemap(const File &);
using Levels = vector<Geo>;
struct Result {
  J tile, edges, stats;
  size_t raw = 0;
};
Result encode(Box, const Levels &, const vector<Feature> &, bool, const File &,
              int);
void build(const J &, string, const File &, const File &, const File &,
           unsigned, int, std::shared_ptr<Basemap> = {});
void windows(const File &, const File &, const vector<string> &, int, bool);
} // namespace chart
