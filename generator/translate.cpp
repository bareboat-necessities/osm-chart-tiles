// Copyright (c) 2026 Mikhail Grushinskiy
#include "buildings.hpp"
#include "pipeline.hpp"
#include "bands.hpp"
#include "shore_index.hpp"
#include <atomic>
#include <tuple>
#include <charconv>
#include <cstring>
#include <cstdlib>
#include <fcntl.h>
#include <gdal.h>
#include <mutex>
#include <ogr_api.h>
#include <syncstream>
#include <sys/mman.h>
#include <sys/resource.h>
#include <thread>
#include <unistd.h>

namespace chart {
namespace {
using Dataset = std::unique_ptr<void, decltype(&GDALClose)>;
Dataset openData(const File &f, unsigned type) {
  Dataset ds(GDALOpenEx(f.c_str(), type, nullptr, nullptr, nullptr), GDALClose);
  check(bool(ds), "open dataset " + f.string());
  return ds;
}
struct Sheet {
  File path;
  ShoreIndex index;
  explicit Sheet(const File &p) : path(p), index(readEntries(p)) {}
  static vector<ShoreIndex::Entry> readEntries(const File &path) {
    vector<ShoreIndex::Entry> entries;
    // The pinned polygon SHX stores record offsets in big-endian 16-bit words.
    auto idx = path;
    idx.replace_extension(".shx");
    std::ifstream f(idx, std::ios::binary);
    f.seekg(100);
    auto size = fs::file_size(path);
    int fd = open(path.c_str(), O_RDONLY);
    check(fd >= 0, "missing shp");
    auto data = (uint8_t *)mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    check(data != MAP_FAILED, "cannot map shp");
    auto unmap = [size](uint8_t *p) { munmap(p, size); };
    std::unique_ptr<uint8_t, decltype(unmap)> owner(data, unmap);
    int id = 0;
    uint32_t record[2];
    while (f.read((char *)record, sizeof(record))) {
      size_t off = size_t(__builtin_bswap32(record[0])) * 2 + 12;
      check(off + sizeof(Box) <= size, "shapefile offset");
      Box b;
      std::memcpy(b.data(), data + off, sizeof(b));
      entries.push_back({b, id++});
    }
    return entries;
  }
};
Geo cut(Raw src, Box window, Raw frame) {
  auto b = extent(src);
  if (!touches(b, window))
    return take(GEOSGeom_createEmptyPolygon_r(ctx()));
  // A floating precision cut keeps the original crossing on interior grid
  // lines. Insert frame nodes before snapping to the common OSM E7 grid.
  Geo g;
  if (b[0] < window[0] || b[1] < window[1] || b[2] > window[2] ||
      b[3] > window[3])
    g = take(GEOSClipByRect_r(ctx(), src, window[0], window[1], window[2],
                              window[3]));
  else
    g = clone(src);
  // Waterway relations can contain both riverbanks and channel lines.
  // Node only the area mask against the tile frame. The original feature
  // keeps all its components for encoding.
  g = surface(std::move(g));
  if (empty(g.get()))
    return g;
  if (!valid(g.get()))
    g = polygonal(g.get());
  if (intersects(g.get(), frame))
    g = minus(g.get(), frame);
  return polygonal(g.get());
}
Geo base(const Sheet &sheet, Box b, Raw frame, double tolerance = 0) {
  // Neighbour cells usually intersect the same one-degree sheets. Each
  // worker owns its GDAL handles and a bounded cache of decoded records.
  struct Cache {
    Dataset db{nullptr, GDALClose};
    map<int, Geo> records;
    size_t bytes = 0;
  };
  (void)ctx(); // initialize GEOS before the per-thread cache
  thread_local map<pair<File, double>, Cache> caches;
  auto &cache = caches[{sheet.path, tolerance}];
  auto &db = cache.db;
  if (!db)
    db = openData(sheet.path, GDAL_OF_VECTOR);
  auto layer = GDALDatasetGetLayer(db.get(), 0);
  vector<Geo> pieces;
  for (int id : sheet.index.query(b, tolerance)) {
    auto item = cache.records.find(id);
    if (item == cache.records.end()) {
      std::unique_ptr<void, decltype(&OGR_F_Destroy)> feature(
          OGR_L_GetFeature(layer, id), OGR_F_Destroy);
      check(bool(feature), "basemap record");
      auto geometry = OGR_F_GetGeometryRef(feature.get());
      check(geometry, "null basemap record");
      Bytes data(OGR_G_WkbSize(geometry));
      check(OGR_G_ExportToWkb(geometry, wkbNDR, data.data()) == OGRERR_NONE,
            "basemap WKB");
      if (cache.bytes + data.size() > (12u << 20) ||
          cache.records.size() >= 48) {
        cache.records.clear();
        cache.bytes = 0;
      }
      cache.bytes += data.size();
      auto shape = fromWkb(data);
      // Reduce an entire immutable Full sheet record before cutting it.
      // Adjacent charts therefore evaluate exactly the same line at a seam.
      if (tolerance)
        shape = take(GEOSSimplify_r(ctx(), shape.get(), tolerance));
      item = cache.records.emplace(id, std::move(shape)).first;
    }
    if (empty(item->second.get())) continue;
    auto piece = cut(item->second.get(), b, frame);
    if (!empty(piece.get()))
      pieces.push_back(std::move(piece));
  }
  return dissolve(std::move(pieces));
}
} // namespace
Geo metres(Raw g, XY center) {
  // Local WGS84 meridian and parallel lengths. Evaluate longitude scale at
  // each latitude to avoid a constant high-latitude scale across a cell.
  return take(GEOSGeom_transformXY_r(
      ctx(), g,
      [](double *x, double *y, void *p) {
        auto origin = *static_cast<XY *>(p);
        double rad = *y * .017453292519943;
        double c = cos(rad), q = 1 - 0.00669437999 * (1 - c * c);
        *x = (*x - origin[0]) * 111319.490793 * c / std::sqrt(q);
        *y = (*y - origin[1]) * 110574.27582 / (q * std::sqrt(q));
        return 1;
      },
      &center));
}
namespace {
// Index the padded input before shoreline filtering or tag removal. Even a
// discarded inland building can disqualify its neighbour in this cell.
struct Buildings {
  const double buildingClearanceMetres = policy.at("buildingClearanceMetres");
  using Tree = std::unique_ptr<GEOSSTRtree, void (*)(GEOSSTRtree *)>;
  static Tree index() {
    Tree tree{GEOSSTRtree_create_r(ctx(), 10),
              [](GEOSSTRtree *t) { GEOSSTRtree_destroy_r(ctx(), t); }};
    check(bool(tree), "building index");
    return tree;
  }
  Tree footprints = index(), sites = index();
  vector<Object *> matches;

  void insert(Object &o, bool includeSites) {
    auto g = o.geometry.get();
    if (dim(g) == 2 && buildingFootprint(o.tags))
      GEOSSTRtree_insert_r(ctx(), footprints.get(), g, &o);
    else if (includeSites && dim(g) != 1 && protectedBuilding(o.tags))
      GEOSSTRtree_insert_r(ctx(), sites.get(), g, &o);
  }

  void query(const Tree &tree, Raw search) {
    matches.clear();
    GEOSSTRtree_query_r(
        ctx(), tree.get(), search,
        [](void *item, void *data) {
          static_cast<vector<Object *> *>(data)->push_back(
              static_cast<Object *>(item));
        },
        &matches);
  }

  bool designated(const Object &o) {
    if (protectedBuilding(o.tags)) return true;
    auto g = o.geometry.get();
    query(sites, g);
    for (auto *site : matches) {
      auto s = site->geometry.get();
      // A POI must be inside the actual walls. A site must cover the
      // entire footprint. Touching a boundary or crossing a hole is not enough.
      auto hit = dim(s) == 0 ? GEOSContains_r(ctx(), g, s)
                             : GEOSCovers_r(ctx(), s, g);
      check(hit != 2, "building site containment");
      if (hit) return true;
    }
    return false;
  }

  bool isolated(const Object &o) {
    auto g = o.geometry.get();
    auto b = extent(g);
    XY origin{(b[0] + b[2]) / 2, (b[1] + b[3]) / 2};
    // Conservative angular search envelope; test the actual polygon gap
    // in a local projection centred on the same footprint in every cell.
    double dy = buildingClearanceMetres / 110000.;
    double lat = std::max(std::abs(b[1]), std::abs(b[3])) + dy;
    double dx = dy / std::max(.000001, std::cos(lat * .017453292519943));
    auto search = rect(pad(b, dx, dy));
    query(footprints, search.get());
    Geo footprint;
    for (auto *other : matches) {
      if (other == &o) continue;
      if (!footprint) footprint = metres(g, origin);
      auto neighbour = metres(other->geometry.get(), origin);
      auto close = GEOSDistanceWithin_r(ctx(), footprint.get(), neighbour.get(),
                                        buildingClearanceMetres);
      check(close != 2, "building distance");
      if (close) return false;
    }
    return true;
  }
};
// Distance to the nearest shoreline is 1-Lipschitz in local metric space.
// Accept or discard a whole interval when its midpoint proves the bound.
// Subdivide only uncertain intervals, merging adjacent runs so no sampling
// vertices are stored. Limit the transition error to half a metre.
Geo waterfront(Raw road, XY center, const Prepared &shore, double band,
               Box cell) {
  vector<Geo> pieces;
  auto metric = metres(road, center);
  if (!shore.within(metric.get(), band))
    return {};
  auto coord = [](const GEOSCoordSequence *seq, unsigned i) {
    XY p;
    check(GEOSCoordSeq_getXY_r(ctx(), seq, i, &p[0], &p[1]), "road coordinate");
    return p;
  };
  auto midpoint = [](XY a, XY b) {
    return XY{(a[0] + b[0]) * .5, (a[1] + b[1]) * .5};
  };
  for (int j = 0; j < GEOSGetNumGeometries_r(ctx(), road); ++j) {
    auto part = GEOSGetGeometryN_r(ctx(), road, j);
    if (dim(part) != 1 || !touches(extent(part), cell))
      continue;
    auto src = GEOSGeom_getCoordSeq_r(ctx(), part);
    auto flat = GEOSGeom_getCoordSeq_r(
        ctx(), GEOSGetGeometryN_r(ctx(), metric.get(), j));
    unsigned count = 0;
    check(src && flat && GEOSCoordSeq_getSize_r(ctx(), src, &count),
          "road vertices");
    vector<XY> run;
    auto flush = [&] {
      if (run.size() > 1)
        pieces.push_back(line(run));
      run.clear();
    };
    for (unsigned i = 1; i < count; ++i) {
      auto a = coord(src, i - 1), b = coord(src, i);
      auto x = coord(flat, i - 1), y = coord(flat, i);
      bool extend = false;
      auto visit = [&](auto &self, XY lo, XY hi, XY l, XY h,
                       double radius) -> void {
        Box box{std::min(lo[0], hi[0]), std::min(lo[1], hi[1]),
                std::max(lo[0], hi[0]), std::max(lo[1], hi[1])};
        if (!touches(box, cell)) {
          flush();
          extend = false;
          return;
        }
        auto m = midpoint(l, h);
        auto point = take(GEOSGeom_createPointFromXY_r(ctx(), m[0], m[1]));
        double d;
        check(GEOSPreparedDistance_r(ctx(), shore.g, point.get(), &d),
              "road distance");
        if (radius > .5 && std::abs(d - band) <= radius) {
          auto mid = midpoint(lo, hi);
          self(self, lo, mid, l, m, radius * .5);
          self(self, mid, hi, m, h, radius * .5);
        } else if (d <= band) {
          if (run.empty())
            run.push_back(lo);
          if (extend)
            run.back() = hi;
          else
            run.push_back(hi);
          extend = true;
        } else {
          flush();
          extend = false;
        }
      };
      visit(visit, a, b, x, y, .5 * std::hypot(x[0] - y[0], x[1] - y[1]));
    }
    flush();
  }
  if (pieces.empty())
    return {};
  return collect(std::move(pieces), GEOS_MULTILINESTRING);
}

bool deepWater(const File &file, Box b, Raw land,
               const vector<Object *> &objects, const J &lock) {
  auto around = pad(b, .25, .25);
  if (!lock.contains("hazardContext") ||
      around != lock.at("hazardContext").get<Box>() ||
      intersects(land, rect(around).get()))
    return false;
  vector<Geo> areas;
  for (auto &item : lock.at("inputs")) {
    auto &url = str(item, "url");
    if (!url.starts_with("https://api.openstreetmap.org/api/0.6/map?bbox="))
      continue;
    Box box;
    std::istringstream in(url.substr(url.find('=') + 1));
    char comma;
    if (in >> box[0] >> comma >> box[1] >> comma >> box[2] >> comma >> box[3])
      areas.push_back(rect(box));
  }
  if (GEOSCovers_r(ctx(), dissolve(std::move(areas)).get(),
                   rect(around).get()) != 1)
    return false;
  for (auto *o : objects)
    for (auto &r : o->roles)
      if (one(r.kind,
              {"Wreck", "Obstruction", "UnderwaterAwashRock", "CautionArea",
               "osea:Shoal", "Sounding", "FoulGround", "osea:CoastalRock"}))
        return false;
  auto ds = openData(file, GDAL_OF_RASTER);
  double t[6];
  if (GDALGetGeoTransform(ds.get(), t) != CE_None || t[1] <= 0 || t[5] >= 0)
    return false;
  int x = floor((around[0] - t[0]) / t[1]),
      y = floor((around[3] - t[3]) / t[5]);
  int w = ceil((around[2] - t[0]) / t[1]) - x,
      h = ceil((around[1] - t[3]) / t[5]) - y;
  if (x < 0 || y < 0 || w <= 0 || h <= 0 ||
      w + x > GDALGetRasterXSize(ds.get()) ||
      h + y > GDALGetRasterYSize(ds.get()))
    return false;
  auto band = GDALGetRasterBand(ds.get(), 1);
  vector<double> depths(w * h);
  vector<uint8_t> mask(w * h);
  if (GDALRasterIO(band, GF_Read, x, y, w, h, depths.data(), w, h, GDT_Float64,
                   0, 0) != CE_None ||
      GDALRasterIO(GDALGetMaskBand(band), GF_Read, x, y, w, h, mask.data(), w,
                   h, GDT_Byte, 0, 0) != CE_None)
    return false;
  for (size_t i = 0; i < mask.size(); i++)
    if (!mask[i] || !std::isfinite(depths[i]) || depths[i] >= -200)
      return false;
  return true;
}
long peak() {
  struct rusage u{};
  getrusage(RUSAGE_SELF, &u);
  return u.ru_maxrss;
}
} // namespace
SheetReader sheetReader(const File &cache) {
  GDALAllRegister();
  auto levels = cfg("basemap").at("levels");
  vector<Sheet> sheets;
  for (auto name : broadLevels) {
    File shape;
    for (auto &[key, value] : levels.at(name).at("components").items()) {
      auto file = cache / "shp" / key;
      check(digest(file) == value.get<string>(), "unverified basemap " + key);
      if (file.extension() == ".shp")
        shape = file;
    }
    sheets.emplace_back(shape);
  }
  return [sheets = std::move(sheets)](Box b, unsigned level) {
    auto frame = boundary(rect(b).get());
    return base(sheets.at(level), pad(b, .01, .01), frame.get(),
                broadTolerance.at(level));
  };
}
struct Basemap {
  vector<Sheet> levels;
  double band, roadBand;
  explicit Basemap(const File &cache) {
    GDALAllRegister();
    auto manifest = readJson(config / "basemap.json");
    for (auto name : {"low", "medium", "high", "full"}) {
      File shape;
      for (auto &[key, value] :
           manifest.at("levels").at(name).at("components").items()) {
        auto file = cache / "shp" / key;
        check(digest(file) == value.get<string>(), "unverified basemap " + key);
        if (file.extension() == ".shp")
          shape = file;
      }
      levels.emplace_back(shape);
    }
    auto controls = cfg("europe");
    band = controls.at("shoreMetres");
    roadBand = controls.at("roadMetres");
    check(roadBand >= 0 && roadBand <= 1000,
          "invalid waterfront road distance");
  }
};
std::shared_ptr<Basemap> basemap(const File &cache) {
  return std::make_shared<Basemap>(cache);
}
namespace {
// Source geometries a cell replaces for its own portrayal. The rows can
// serve further cells, which must see the source again.
struct Held {
  vector<std::tuple<Object *, Geo, Box>> held;
  ~Held() {
    for (auto &[o, g, b] : held)
      o->geometry = std::move(g), o->box = b;
  }
};
// OSM often maps one lighthouse twice, as a node with its light and as the
// outline of its tower. Chart the tower once and each of its lights once.
// Two outlines belong together only when they touch, since an old and a new
// tower can stand a few metres apart. A point joins the nearest outline.
void mergeLighthouses(vector<Object *> &context, vector<Object *> &inside,
                      const Held &footprints, XY center, J &stats) {
  struct Shape {
    Object *o;
    Geo metric;
    Box box;
    bool outline;
  };
  using Tower = vector<const Shape *>;
  const double reach = policy.at("landmark").at("lighthouseTwinMetres");
  auto shape = [&](Object *o) {
    Raw source = o->geometry.get();
    for (auto &[held, g, box] : footprints.held)
      if (held == o)
        source = g.get();
    double dy = reach / 110000,
           dx = dy / std::max(.05, cos(o->xy[1] * 0.0174532925199));
    return Shape{o, metres(source, center), pad(extent(source), dx, dy),
                 dim(source) == 2};
  };
  auto distance = [](const Shape &a, const Shape &b) {
    double d = HUGE_VAL;
    if (touches(a.box, b.box))
      check(GEOSDistance_r(ctx(), a.metric.get(), b.metric.get(), &d),
            "lighthouse distance");
    return d;
  };
  auto away = [&](const Shape &s, const Tower &tower) {
    double d = HUGE_VAL;
    for (auto *m : tower)
      d = std::min(d, distance(s, *m));
    return d;
  };
  vector<Shape> mapped, lights;
  for (auto *o : context) {
    if (dim(o->geometry.get()) != 0)
      continue;
    if (supportsLight(o->tags) &&
        std::ranges::any_of(o->roles,
                            [](auto &r) { return r.kind == "Landmark"; }))
      mapped.push_back(shape(o));
    else if (bareLight(*o))
      lights.push_back(shape(o));
  }
  if (mapped.empty())
    return;
  // Outlines first, then the points on them, then the points on their own.
  std::ranges::sort(mapped, [](auto &a, auto &b) {
    return std::tie(b.outline, a.o->key) < std::tie(a.outline, b.o->key);
  });
  vector<Tower> towers;
  auto join = [&](const Shape &s, double limit, auto accept) {
    Tower joined{&s};
    std::erase_if(towers, [&](Tower &t) {
      if (!accept(t) || away(s, t) > limit)
        return false;
      joined.insert(joined.end(), t.begin(), t.end());
      return true;
    });
    towers.push_back(std::move(joined));
  };
  for (auto &s : mapped) {
    if (s.outline) {
      join(s, 0, [](auto &) { return true; });
      continue;
    }
    Tower *nearest = nullptr;
    double closest = reach;
    for (auto &t : towers)
      if (std::ranges::any_of(t, [](auto *m) { return m->outline; }))
        if (double d = away(s, t); d <= closest && (!nearest || d < closest))
          closest = d, nearest = &t;
    if (nearest)
      nearest->push_back(&s);
    else
      join(s, reach, [](auto &t) {
        return std::ranges::none_of(t, [](auto *m) { return m->outline; });
      });
  }
  auto details = [](const Object &o) {
    int n = 0;
    for (auto &[k, v] : o.tags.items())
      n += k.starts_with("seamark:light:");
    return n;
  };
  // Prefer the mapping that describes the light best, then a named one.
  auto better = [&](const Object *a, const Object *b) {
    auto rank = [&](const Object *o) {
      return std::pair(-details(*o), names(o->tags).empty());
    };
    auto x = rank(a), y = rank(b);
    return x != y ? x < y : a->key < b->key;
  };
  set<const Object *> dropped;
  for (auto &tower : towers) {
    if (std::ranges::none_of(tower,
                             [](auto *m) { return lighthouse(m->o->tags); }))
      continue;
    vector<Object *> members, lit;
    for (auto *m : tower)
      members.push_back(m->o);
    std::ranges::sort(members, better);
    auto &main = *members.front();
    for (auto *o : members | std::views::drop(1)) {
      if (!main.twin || (names(main.twin->tags).empty() &&
                         !names(o->tags).empty()))
        main.twin = o;
      // Without a range, a bare major light says how far the tower shows.
      if (str(o->tags, "seamark:type") == "light_major" &&
          std::ranges::none_of(main.tags.items(), [](auto &e) {
            return e.key().starts_with("seamark:light:") &&
                   e.key().ends_with(":range");
          }))
        main.reach = std::max(main.reach, 10.);
      std::erase_if(o->roles, [](auto &r) {
        return one(r.kind, {"Landmark", "Building"});
      });
      add(stats, "lighthouseTwins");
    }
    auto shines = [](const Object *o) {
      return std::ranges::any_of(o->roles,
                                 [](auto &r) { return r.kind == "light"; });
    };
    std::ranges::copy_if(members, std::back_inserter(lit), shines);
    for (auto &l : lights)
      if (shines(l.o) && away(l, tower) <= reach)
        lit.push_back(l.o);
    std::ranges::sort(lit, better);
    vector<Object *> shown;
    for (auto *o : lit) {
      if (std::ranges::all_of(shown, [&](auto *s) {
            return ownLight(o->tags, s->tags);
          })) {
        shown.push_back(o);
        continue;
      }
      std::erase_if(o->roles, [](auto &r) { return r.kind == "light"; });
      add(stats, "lighthouseLightCopies");
      if (std::ranges::find(members, o) == members.end())
        members.push_back(o);
    }
    for (auto *o : members)
      // A mapping outside the cell already counts as context-only.
      if (o->roles.empty() && dropped.insert(o).second &&
          std::ranges::find(inside, o) != inside.end()) {
        add(stats["rejections"], "duplicate-lighthouse");
        stats["rejectedNautical"].push_back({o->key, "duplicate-lighthouse"});
      }
  }
  auto gone = [&](Object *o) { return dropped.contains(o); };
  std::erase_if(context, gone);
  std::erase_if(inside, gone);
}
struct Area {
  Raw src;
  Geo clipped;
  double size;
};
Levels compose(const Basemap &map, Box window, Raw frame,
               vector<Object *> &waters, vector<Object *> &islands) {
  vector<Area> wet;
  vector<Geo> dry;
  for (auto *o : waters) {
    auto g = o->geometry.get();
    wet.push_back(
        {g, cut(g, window, frame), o->fullArea ? o->fullArea : area(g)});
  }
  for (auto *o : islands) {
    auto island = o->geometry.get();
    auto g = cut(island, window, frame);
    if (empty(g.get()))
      continue;
    auto size = o->fullArea ? o->fullArea : area(island);
    vector<Geo> holes;
    for (auto &w : wet)
      if (w.size < size && intersects(g.get(), w.clipped.get()))
        holes.push_back(clone(w.clipped.get()));
    if (!holes.empty()) {
      auto lakes = surface(dissolve(std::move(holes)));
      g = surface(minus(g.get(), lakes.get()));
    }
    dry.push_back(std::move(g));
  }
  vector<Geo> water;
  for (auto &w : wet)
    water.push_back(std::move(w.clipped));
  auto removed = surface(dissolve(std::move(water)));
  auto added = surface(dissolve(std::move(dry)));
  Levels levels;
  vector<Bytes> original;
  for (auto &sheet : map.levels) {
    auto land = surface(base(sheet, window, frame));
    // Identical base geometry is common inland. Apply complete OSM
    // corrections once without collapsing any distinct representation.
    auto input = wkb(land.get());
    auto prev = std::find(original.begin(), original.end(), input);
    if (prev != original.end()) {
      levels.push_back(clone(levels[prev - original.begin()].get()));
      original.push_back({});
      continue;
    }
    original.push_back(std::move(input));
    if (!empty(removed.get()))
      land = surface(minus(land.get(), removed.get()));
    if (!empty(added.get()))
      land = take(GEOSUnionPrec_r(ctx(), land.get(), added.get(), 1e-7));
    // Precision overlays already yield polygonal E7 output. Avoid a full
    // validation and clone here. The clipped partition is validated on write.
    if ((type(land.get()) == GEOS_POLYGON ||
         type(land.get()) == GEOS_MULTIPOLYGON) &&
        GEOSGeom_getPrecision_r(ctx(), land.get()) == 1e-7)
      levels.push_back(std::move(land));
    else
      levels.push_back(polygonal(land.get()));
  }
  return levels;
}
Result generate(const Basemap &map, Objects &objects, Box b, double context,
                const File &out, int level, const File &model = {},
                const J &lock = J()) try {
  Held footprints;
  auto start = Clock::now();
  auto stats = report();
  auto cell = rect(b), frame = boundary(cell.get());
  auto window = pad(b, context, context);
  auto mask = rect(window);
  vector<Object *> waters, islands;
  vector<Geo> channels;
  Buildings buildings;
  const bool includeSites = policy.at("buildingSiteContainment");
  vector<Object *> candidates;
  for (auto &[k, o] : objects) {
    auto g = o.geometry.get();
    if (empty(g) || !intersects(mask.get(), g))
      continue;
    auto &t = o.tags;
    buildings.insert(o, includeSites);
    o.roles = classify(t);
    // A resolved boating relation can supply the role for a member stream.
    if (o.roles.empty() && str(t, "waterway") != "stream")
      continue;
    if (dim(g) == 2) {
      if (water(t)) {
        waters.push_back(&o);
      } else if (island(t) && str(t, "boundary") != "administrative")
        islands.push_back(&o);
    }
    candidates.push_back(&o);
  }
  XY center{(b[0] + b[2]) / 2, (b[1] + b[3]) / 2};
  selectWaterways(candidates, center, stats);
  selectLakes(candidates, waters, window, stats);
  std::erase_if(candidates, [](auto *o) { return o->roles.empty(); });
  auto levels = compose(map, window, frame.get(), waters, islands);
  if (lock.is_object() && lock.value("veniceControl", false)) {
    auto point = [](double x, double y) {
      return take(GEOSGeom_createPointFromXY_r(ctx(), x, y));
    };
    auto site = point(12.34, 45.435), channel = point(12.35, 45.41);
    for (auto &dry : levels)
      check(intersects(site.get(), dry.get()) &&
                !intersects(channel.get(), dry.get()),
            "Venice surface regression");
  }
  auto sea = minus(mask.get(), levels.back().get());
  trimIsolatedChannels(candidates, sea.get(), b, window, context, stats);
  for (auto *op : candidates) {
    auto &t = op->tags;
    auto g = op->geometry.get();
    if (dim(g) == 1 &&
        (op->riverScale > 0 || op->riverScale == -1 ||
         one(str(t, "waterway"), {"tidal_channel", "fairway"})))
      each(g, [&](Raw part) {
        if (dim(part) == 1)
          channels.push_back(clone(part));
      });
  }
  trimIsolatedLakes(levels.back(), sea, candidates, waters, b, window,
                    std::max(map.band, map.roadBand), stats);
  for (auto *o : waters)
    stats["waterCorrections"].push_back(
        {o->key, J::array({o->origin[0], o->origin[1], o->origin[2]})});
  std::erase_if(candidates, [](auto *o) { return o->roles.empty(); });
  auto surfaceTime = seconds(start);
  auto land = levels.back().get();
  // On GEOS 3.12 a generic GeometryCollection falls back to repeated
  // topology tests. A MultiLineString lets GEOS index all channel segments
  // once per padded window without joining disconnected waterways.
  auto lines = collect(std::move(channels), GEOS_MULTILINESTRING);

  // Keep all valid water corrections and in-water hazard tests. A rejected
  // riverbank must not recruit roads and buildings along its length.
  auto contextBoundary = boundary(land);
  vector<Geo> minor;
  for (auto *o : waters)
    if (o->riverScale == -2)
      minor.push_back(cut(o->geometry.get(), window, frame.get()));
  bool trimmed = !minor.empty();
  if (trimmed)
    contextBoundary = minus(contextBoundary.get(), dissolve(std::move(minor)).get());
  auto shore = metres(contextBoundary.get(), center);
  Prepared shoreline(shore.get()), wet(sea.get()), channelsIndex(lines.get());
  vector<Object *> contextObjects, inside;
  set<const Object *> designated;
  Objects roads;
  // Snapshot physical structures before distance rules drop their roles.
  vector<Object *> structures;
  bool lone = false;
  for (auto *op : candidates) {
    lone |= loneLateralLight(*op);
    if (std::ranges::any_of(op->roles,
                            [](auto &r) { return structure(r.kind); }))
      structures.push_back(op);
  }
  // Shore services stay only within a walk of a landing place. The rest of a
  // building's roles decide whether it is drawn at all.
  {
    vector<Geo> places;
    for (auto *op : candidates)
      if (landing(op->tags))
        places.push_back(metres(op->geometry.get(), center));
    auto landings = collect(std::move(places));
    Prepared harbour(landings.get());
    for (auto *op : candidates)
      std::erase_if(op->roles, [&](auto &r) {
        if (!ashore(r.kind))
          return false;
        auto here = metres(op->geometry.get(), center);
        const double reach = r.near != -4 ? r.near
            : policy.at("landing").at(str(op->tags, "amenity") == "hospital" ? "hospitalMetres" : "metres").get<double>();
        const auto &from = r.near == -4 ? landings : shore;
        if (empty(from.get()) || !(r.near == -4 ? harbour : shoreline).within(here.get(), reach))
          return true;
        r.near = 0;
        return false;
      });
  }
  std::erase_if(candidates, [&](auto *op) {
    if (!op->roles.empty())
      return false;
    add(stats, "candidates");
    add(stats["rejections"], "far-from-landing");
    return true;
  });
  for (auto *op : candidates) {
    auto &o = *op;
    auto &t = o.tags;
    auto &k = o.key;
    Raw g = o.geometry.get();
    add(stats, "candidates");
    for (auto &r : o.roles)
      add(stats["candidateFamilies"], r.kind);
    bool ordinary = o.roles.size() == 1 && o.roles.front().kind == "Building" &&
                    !std::ranges::any_of(t.items(), [](auto &e) {
                      return e.key().starts_with("seamark:");
                    });
    auto reject = [&](const string &cause) {
      add(stats["rejections"], cause);
      if (!ordinary)
        stats["rejectedNautical"].push_back({k, cause});
    };
    if (o.roles.size() == 1 && one(o.roles.front().kind, {"Road", "Railway"})) {
      Geo selected;
      auto band = map.roadBand;
      auto &h = str(t, "highway");
      if (!h.empty() && !protectedRoad(t) && !one(h, {"motorway", "trunk", "primary", "secondary",
          "motorway_link", "trunk_link", "primary_link", "secondary_link"})) {
        auto tier = h.starts_with("tertiary") ? 0 :
            one(h, {"residential", "unclassified", "living_street"}) ? 1 : 2;
        band = std::min(band, policy.at("minorRoadMetres").at(tier).get<double>());
      }
      if (dim(g) == 1 && map.roadBand > 0 && !empty(shore.get()) &&
          touches(extent(g), b))
        selected =
            waterfront(g, center, shoreline, band, pad(b, .001, .001));
      if (!selected || !intersects(selected.get(), cell.get())) {
        add(stats["rejections"], "outside-road-band");
        continue;
      }
      // Keep the complete way's anchor and extent for consistent ownership
      // and scale, even when neighbouring jobs keep different sections.
      auto &road = roads[k];
      road = {k,       t,         o.origin, std::move(selected),
              o.roles, anchor(g), extent(g)};
      for (auto it = road.tags.begin(); it != road.tags.end();)
        if (!marineRoadKey(it.key()) && !it.key().starts_with("name:") &&
            !one(it.key(), {"highway", "railway", "name", "loc_name", "int_name", "alt_name",
                            "short_name", "official_name", "access"})) {
          add(stats["excluded"], "road-context/" + it.key());
          it = road.tags.erase(it);
        } else
          ++it;
      inside.push_back(&road);
      continue;
    }
    if (ordinary) {
      if (dim(g) != 2 || !intersects(g, cell.get()) || empty(shore.get()) ||
          !shoreline.within(metres(g, center).get(), map.band)) {
        reject("outside-building-band");
        continue;
      }
      bool special = buildings.designated(o);
      if (special) designated.insert(op);
      if (!special && !buildings.isolated(o)) {
        reject("nearby-building");
        continue;
      }
      for (auto it = t.begin(); it != t.end();) {
        // Windows reuse footprints in adjacent cells. Preserve both parts
        // of the national office classification when stripping private tags.
        if (special && (protectedTag(t, it.key()) ||
                        (it.key() == "office" && str(t, "office") == "government" &&
                         (protectedTag(t, "admin_level") ||
                          protectedTag(t, "government:level"))))) {
          ++it;
          continue;
        }
        if (!one(it.key(), {"building", "height", "building:levels",
                            "building:material"})) {
          add(stats["excluded"], "building-privacy/" + it.key());
          it = t.erase(it);
        } else
          ++it;
      }
    } else {
      std::erase_if(o.roles, [&](auto &r) {
        if (r.kind == "LandElevation")
          return dim(g) != 0 || wet.hits(g);
        // A range that merely touches a stream or a beach stays off the
        // chart. The seaward part of a coastal one belongs on it.
        if (r.near == -3) {
          if (!wet.hits(g))
            return true;
          if (dim(g) != 2)
            return dim(g) != 0;
          auto inside = cut(g, window, frame.get());
          double total = area(inside.get());
          double water = area(clip(inside.get(), sea.get()).get());
          double metres2 = water * 111320 * 111320 * cos(center[1] * 0.0174532925199);
          return water < total / 10 && metres2 < 1e6;
        }
        // A feature inside a lake can be kilometres from a shoreline.
        if (r.near == -2) {
          // A waterside location alone cannot establish boat access.
          if (wet.hits(g))
            return false;
          return dim(g) != 2 || !t.contains("building") || empty(shore.get()) ||
                 !shoreline.within(metres(g, center).get(), map.band);
        }
        if (r.near < 0) {
          if (wet.hits(g) || channelsIndex.hits(g))
            return false;
          // A snapped bridge endpoint can differ from the GEOS water
          // boundary by a fraction of an E7 unit. Keep small reserves
          // immediately adjoining the water independently of protection.
          if (r.kind == "RestrictedArea" && !empty(shore.get()))
            return !shoreline.within(metres(g, center).get(), 1.0);
          return !wet.within(g, 1e-7);
        }
        if (r.near > 0 && (wet.hits(g) || channelsIndex.hits(g)))
          return false;
        return r.near > 0 &&
               (empty(shore.get()) ||
                !shoreline.within(metres(g, center).get(), r.near));
      });
      if (o.roles.empty()) {
        reject("no-water-context");
        continue;
      }
    }
    if (!o.fullArea) {
      o.box = extent(g);
      o.xy = anchor(g);
    }
    // S-101 charts these at a point, whatever outline the source has.
    if (dim(g) > 0 && pointOnly(o)) {
      footprints.held.emplace_back(&o, std::move(o.geometry), o.box);
      o.geometry = take(GEOSGeom_createPointFromXY_r(ctx(), o.xy[0], o.xy[1]));
      g = o.geometry.get();
      o.box = {o.xy[0], o.xy[1], o.xy[0], o.xy[1]};
    }
    // A lighthouse is charted at a point. A footprint a few metres across
    // would only show as a fill without the tower symbol.
    if (dim(g) == 2 && lighthouse(t) &&
        std::ranges::any_of(o.roles,
                            [](auto &r) { return r.kind == "Landmark"; })) {
      double across = 111320 * std::max(o.box[3] - o.box[1],
                                        (o.box[2] - o.box[0]) *
                                            cos(o.xy[1] * 0.0174532925199));
      if (across <= policy.at("landmark").at("lighthouseFootprintMetres")
                        .get<double>()) {
        footprints.held.emplace_back(&o, std::move(o.geometry), o.box);
        o.geometry = take(GEOSGeom_createPointFromXY_r(ctx(), o.xy[0], o.xy[1]));
        g = o.geometry.get();
        o.box = {o.xy[0], o.xy[1], o.xy[0], o.xy[1]};
        add(stats, "lighthousePoints");
      }
    }
    o.density = 0;
    o.twin = nullptr;
    o.rank = 0;
    o.approach = 0;
    contextObjects.push_back(op);
    if (intersects(cell.get(), g))
      inside.push_back(op);
    else
      reject("context-only");
  }
  mergeLighthouses(contextObjects, inside, footprints, center, stats);
  // A light named as a lighthouse stands on one, unless a mapped lighthouse
  // or another light already promoted this way stands within reach. A
  // mapped lighthouse shows at the scales of a light mapped beside it.
  {
    double reach = policy.at("landmark").at("lighthouseMetres");
    vector<Object *> houses;
    set<Object *> promoted;
    for (auto *s : structures)
      if ((lighthouse(s->tags) || s->twin) &&
          std::ranges::any_of(s->roles,
                              [](auto &r) { return r.kind == "Landmark"; }))
        houses.push_back(s);
    for (auto *op : contextObjects) {
      auto &o = *op;
      Raw g = o.geometry.get();
      if (dim(g) != 0 || !bareLight(o))
        continue;
      bool named = lighthouse(o.tags);
      double range = str(o.tags, "seamark:type") == "light_major" ? 10 : 0;
      // A range in plain nautical miles only. Other units stay in the source.
      for (auto &[k, v] : o.tags.items())
        if (k.starts_with("seamark:light:") && k.ends_with(":range")) {
          auto &text = v.get_ref<const string &>();
          double d;
          auto [end, error] = std::from_chars(
              text.data(), text.data() + text.size(), d, std::chars_format::fixed);
          if (error == std::errc() && end == text.data() + text.size())
            range = std::max(range, d);
        }
      if (!named && range <= 0)
        continue;
      auto here = metres(g, center);
      Prepared spot(here.get());
      double dy = reach / 110000,
             dx = dy / std::max(.05, cos(o.xy[1] * 0.0174532925199));
      auto around = pad(o.box, dx, dy);
      bool near = false;
      // The nearest mapped lighthouse is the one the light stands on.
      Object *host = nullptr;
      double closest = reach;
      for (auto *s : houses) {
        if (s == op || !touches(extent(s->geometry.get()), around))
          continue;
        auto there = metres(s->geometry.get(), center);
        if (!spot.within(there.get(), reach))
          continue;
        near = true;
        double d;
        check(GEOSDistance_r(ctx(), here.get(), there.get(), &d),
              "lighthouse distance");
        if (!promoted.contains(s) && d <= closest)
          closest = d, host = s;
      }
      if (host)
        host->reach = std::max(host->reach, range);
      if (near || !named)
        continue;
      o.roles.insert(o.roles.begin(), Role{"Landmark", 0, true});
      houses.push_back(op);
      promoted.insert(op);
      structures.push_back(op);
    }
  }
  // A single red or green light alone in open water stands on a lateral
  // buoy. Breakwater heads, piers, piles, rocks and separately mapped marks
  // keep the light on its own. The buoy records that it was inferred.
  if (lone) {
    auto &rule = policy.at("aids").at("loneLight");
    double clearance = rule.at("landMetres"), reach = rule.at("structureMetres");
    // Clearance counts every bank, including those of rejected minor rivers.
    Geo banks;
    std::optional<Prepared> full;
    if (trimmed) {
      banks = metres(boundary(land).get(), center);
      full.emplace(banks.get());
    }
    Raw edge = full ? banks.get() : shore.get();
    const Prepared &coast = full ? *full : shoreline;
    for (auto *op : contextObjects) {
      auto &o = *op;
      Raw g = o.geometry.get();
      if (dim(g) != 0 || !loneLateralLight(o) || !wet.hits(g))
        continue;
      auto here = metres(g, center);
      if (!empty(edge) && coast.within(here.get(), clearance))
        continue;
      Prepared spot(here.get());
      double dy = reach / 110000,
             dx = dy / std::max(.05, cos(o.xy[1] * 0.0174532925199));
      auto around = pad(o.box, dx, dy);
      if (std::ranges::none_of(structures, [&](const Object *s) {
            return s != op && touches(extent(s->geometry.get()), around) &&
                   spot.within(metres(s->geometry.get(), center).get(), reach);
          }))
        o.roles.insert(o.roles.begin(), Role{"LateralBuoy", 0, true});
    }
  }
  visibility(contextObjects, b);
  vector<Feature> features;
  for (auto *o : inside) {
    auto parts = translate(*o, stats);
    // The band publisher only screens ordinary waterfront context.
    // Keep the original source tags separate from the containing site.
    if (designated.contains(o))
      for (auto &f : parts)
        f.component.waterfront = false;
    add(stats, "retained");
    for (auto &f : parts)
      features.push_back(std::move(f));
  }
  double mappingTime = seconds(start) - surfaceTime;
  bool deep = !model.empty() && deepWater(model, b, land, contextObjects, lock);
  auto result = encode(b, levels, features, deep, out, level);
  // Preserve per-cell evidence instead of conflating a complete surface
  // with complete nautical input. Ingestion failures are source-wide.
  result.tile["coverageEvidence"] = {
      {"candidates", stats.value("candidates", 0)},
      {"retained", stats.value("retained", 0)},
      {"missingReferences", stats.value("rejections", J::object())
                                .value("missing-reference", 0)}};
  if (stats.value("isolatedLakeCandidates", 0)) {
    result.tile["coverageEvidence"]["isolatedLakeCandidates"] =
        stats.at("isolatedLakeCandidates");
    result.tile["coverageEvidence"]["isolatedLakesRemoved"] =
        stats.at("isolatedLakesRemoved");
  }
  result.stats = std::move(stats);
  std::osyncstream(std::cout)
      << tileId(b) << " features " << result.tile["features"] << " bytes "
      << result.tile["length"] << " surfaces " << surfaceTime << " mapping "
      << mappingTime << " encode+verify "
      << seconds(start) - surfaceTime - mappingTime << " s\n";
  return result;
} catch (const std::exception &e) {
  throw std::runtime_error("tile " + tileId(b) + ": " + e.what());
}
// Fingerprint the resolved, padded input, after cross-extract revision
// selection. A dated URL alone must not invalidate an unchanged cell.
string cellKey(const string &version, Box b, double context, int level,
               const Objects &rows) {
  string data = serial(J::array({version, b, context, level}));
  for (const auto &[id, o] : rows) {
    // Routing may clip a polygon while retaining its original extent and area.
    data += serial(J::array({id, o.tags, o.origin, o.xy, o.box, o.fullArea}));
    data += hash(wkb(o.geometry.get()));
  }
  return hash(data);
}

std::optional<Result> restoreCell(const File &out, Box b, const string &key) {
  const string name = tileId(b) + ".osea";
  const File dir = "previous-cells";
  if (!fs::exists(dir / (name + ".json")))
    return {};
  try {
    auto record = readJson(dir / (name + ".json"));
    if (str(record, "key") != key)
      return {};
    auto &value = record.at("result");
    check(hash(serial(value)) == str(record, "checksum"), "cell metadata");
    Result r{value.at("tile"), value.at("edges"), value.at("stats"),
             value.at("raw").get<size_t>()};
    auto &t = r.tile;
    check(str(t, "id") == name && t.at("bounds") == b, "cell bounds");
    auto size = t.at("length").get<size_t>();
    check(fs::file_size(dir / name) == size && str(t, "sha256").size() == 64,
          "cell length or digest");
    osea::source::verify({dir / name, 0, size, str(t, "sha256"), name, b,
                          t.at("display").get<Box>()});
    fs::copy_file(dir / name, out / name, fs::copy_options::overwrite_existing);
    return r;
  } catch (const std::exception &e) {
    std::osyncstream(std::cerr) << "Rebuilding " << name << ": " << e.what() << '\n';
    return {};
  }
}

void rememberCell(const File &out, Box b, const string &key, const Result &r) {
  const File dir = "next-cells";
  const string name = tileId(b) + ".osea";
  fs::create_directories(dir);
  fs::copy_file(out / name, dir / name, fs::copy_options::overwrite_existing);
  J value = {{"tile", r.tile}, {"edges", r.edges}, {"stats", r.stats},
             {"raw", r.raw}};
  save(dir / (name + ".json"),
       serial({{"key", key}, {"checksum", hash(serial(value))}, {"result", value}}));
}

void mergeStats(J &totals, const J &part) {
  for (auto &[key, data] : part.items()) {
    if (data.is_object()) {
      if (!totals.contains(key))
        totals[key] = J::object();
      for (auto &[label, n] : data.items())
        add(totals[key], label, n.get<int64_t>());
    } else if (data.is_number_integer())
      add(totals, key, data.get<int64_t>());
  }
}
} // namespace

void build(const J &plan, string job, const File &cache, const File &src,
           const File &out, unsigned workers, int level,
           std::shared_ptr<Basemap> base) try {
  auto start = Clock::now();
  fs::create_directories(out);
  fs::remove(out / ("worker-" + job + ".failure.txt"));
  auto &assignment = plan.at("jobs").at(job);
  J meta = J::object();
  for (auto &n : assignment.at("inputs")) {
    string key = n;
    check(key.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-_") ==
              string::npos,
          "invalid source key");
    auto m = readJson(src / (key + ".json"));
    check(str(m, "revisionSha256") == digest(src / (key + ".versions")) &&
              str(m, "url") == str(plan.at("sources"), key),
          "source mismatches plan");
    meta[key] = std::move(m);
  }
  if (!base)
    base = basemap(cache);
  double context = plan.at("policy").at("contextDegrees");
  auto &cells = assignment.at("cells");
  vector<Result> results(cells.size());
  const char *version = std::getenv("OSEA_CELL_VERSION");
  std::atomic_size_t reused{0};
  std::atomic_size_t next{0};
  std::mutex mutex;
  std::exception_ptr error;
  auto run = [&]() {
    try {
      while (true) {
        size_t i = next++;
        if (i >= cells.size())
          break;
        auto &entry = cells.at(i);
        Cell c = entry[0];
        Box b = bounds(c[0], c[1]);
        J overlap = J::object();
        auto rows = load(src, meta, c, entry[1], &overlap);
        string key;
        std::optional<Result> prior;
        if (version && *version) {
          key = cellKey(version, b, context, level, rows);
          prior = restoreCell(out, b, key);
          if (prior)
            ++reused;
        }
        auto r = prior ? std::move(*prior)
                       : generate(*base, rows, b, context, out, level);
        if (!key.empty())
          rememberCell(out, b, key, r);
        r.tile["inputs"] = entry[1];
        r.tile["coverageEvidence"]["overlap"] = std::move(overlap);
        auto data = serial(r.stats);
        save(out / (tileId(b) + ".evidence.zst"),
             compress(std::span((const uint8_t *)data.data(), data.size()), 3));
        r.stats.erase("rejectedNautical");
        r.stats.erase("waterCorrections");
        results[i] = std::move(r);
      }
    } catch (...) {
      std::lock_guard guard(mutex);
      next = cells.size();
      if (!error)
        error = std::current_exception();
    }
  };
  {
    vector<std::jthread> threads;
    for (unsigned i = 0; i < workers; i++)
      threads.emplace_back(run);
  }
  if (error)
    std::rethrow_exception(error);
  if (version && *version)
    std::cout << "Reused " << reused.load() << "/" << cells.size() << " cells\n";
  J tiles = J::array(), edges = J::array(), total = J::object();
  for (auto &r : results) {
    mergeStats(total, r.stats);
    add(total, "rawBytes", r.raw);
    add(total, "outputBytes", r.tile.at("length").get<int64_t>());
    tiles.push_back(std::move(r.tile));
    for (auto &edge : r.edges)
      edges.push_back(std::move(edge));
  }
  for (auto &v : meta)
    v.erase("files");
  J manifest = {
      {"job", job},      {"tiles", tiles},  {"plan", hash(serial(plan))},
      {"sources", meta}, {"report", total}, {"peakKiB", peak()},
      {"edges", edges}};
  save(out / ("worker-" + job + ".json"), serial(manifest));
  std::cout << "verified " << tiles.size() << " cells in " << seconds(start)
            << " s peak " << peak() << " KiB\n";
} catch (const std::exception &e) {
  // Grouped workers call build directly, bypassing the single-job CLI.
  save(out / ("worker-" + job + ".failure.txt"), string(e.what()));
  throw;
}
void windows(const File &cache, const File &out, const vector<string> &regions,
             int level, bool bathy) {
  auto base = basemap(cache);
  auto lock = readJson(cache / "lock.json");
  auto specs = cfg("europe");
  for (const auto &name : regions)
    check(specs.at("regions").contains(name), "unknown region " + name);
  fs::create_directories(out);
  File model = cache / "etopo.tif";
  if (bathy)
    check(digest(model) == str(readJson(config / "etopo.json"), "sha256"),
          "ETOPO hash");
  for (auto &[region, spec] : specs.at("regions").items()) {
    if (!regions.empty() &&
        std::find(regions.begin(), regions.end(), region) == regions.end())
      continue;
    auto start = Clock::now();
    auto &reg = lock.at(region);
    check(reg.at("view") == spec.at("view"), "window mismatch");
    vector<File> files;
    int primary = 0;
    size_t bytes = 0;
    for (auto &item : reg.at("inputs")) {
      if (!item.value("referencesOnly", false)) {
        check(primary == int(files.size()), "reference input order");
        ++primary;
      }
      auto path = cache / str(item, "file");
      check(digest(path) == str(item, "sha256"),
            "changed window file " + path.string());
      files.push_back(path);
      bytes += fs::file_size(path);
    }
    Box b = reg.at("view");
    Objects rows;
    auto addRecord = [&](const string &k, const J &t, const J &origin, Raw g) {
      auto i = rows.find(k);
      if (i == rows.end() || i->second.origin[0] < origin[0])
        rows[k] = {k, t, origin, clone(g)};
    };
    auto input = ingest(files, 0, primary, addRecord, false, {pad(b, .6, .6)});
    auto validation = reg;
    if (region == "venice") {
      auto relation = rows.find("r3049430");
      check(relation != rows.end() && water(relation->second.tags) &&
                dim(relation->second.geometry.get()) == 2,
            "lagoon relation lost");
      auto &members = relation->second.origin[3];
      if (std::ranges::find(members, J::array({"w897157094", "outer"})) !=
          members.end()) {
        auto channel =
            take(GEOSGeom_createPointFromXY_r(ctx(), 12.1429278, 45.3405371));
        check(intersects(channel.get(), relation->second.geometry.get()),
              "nested lagoon water lost");
      }
      validation["veniceControl"] = true;
    }
    J tiles = J::array(), total = report();
    total["inputBytes"] = bytes;
    for (int x = floor(b[0] * 4); x < ceil(b[2] * 4); x++)
      for (int y = floor(b[1] * 4); y < ceil(b[3] * 4); y++) {
        auto r = generate(*base, rows, bounds(x, y), .26, out, level,
                          bathy && input["rejected"].empty() &&
                                  reg.contains("hazardContext")
                              ? model
                              : File{},
                          validation);
        r.tile["region"] = region;
        r.tile["seams"] = seams(bounds(x, y), r.edges);
        tiles.push_back(r.tile);
        mergeStats(total, r.stats);
        for (auto key : {"waterCorrections", "rejectedNautical"})
          for (auto &item : r.stats[key])
            total[key].push_back(item);
        add(total, "rawBytes", r.raw);
        add(total, "outputBytes", r.tile["length"].get<int64_t>());
      }
    total["rejectedDuringIngestion"] = input["rejected"];
    total["seconds"] = seconds(start);
    total["peakKiB"] = peak();
    J product = {{"region", region}, {"sources", reg},      {"tiles", tiles},
                 {"level", level},   {"bathymetry", bathy}, {"step", .25}};
    save(out / (region + ".report.json"), serial(total));
    save(out / (region + ".region.json"), serial(product));
  }
}
} // namespace chart
