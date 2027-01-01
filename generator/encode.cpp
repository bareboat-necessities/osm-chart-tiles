// Copyright (c) 2026 Mikhail Grushinskiy
#include "bands.hpp"
namespace chart {
namespace {
using Paths = vector<vector<int32_t>>;
bool onGrid(int x, int y, int a, int b) {
  return (x == a && x % 2500000 == 0) || (y == b && y % 2500000 == 0);
}
// A simplified ring may span both a true bank and a cut. Keep exactly
// the intervals attested by the Full surface, even on a shared cell edge.
void drawBanks(Paths &paths, int x, int y, int a, int b,
               std::span<const GridBank> banks) {
  bool vertical = x == a;
  int coordinate = vertical ? x : y;
  int u = vertical ? y : x, v = vertical ? b : a;
  vector<pair<int, int>> parts;
  for (auto &bank : banks) {
    if (bank.vertical != vertical || bank.coordinate != coordinate) continue;
    int lo = std::max(std::min(u, v), bank.low);
    int hi = std::min(std::max(u, v), bank.high);
    if (lo < hi) parts.emplace_back(lo, hi);
  }
  std::sort(parts.begin(), parts.end());
  int end = std::min(u, v);
  for (auto [lo, hi] : parts) {
    lo = std::max(lo, end);
    if (lo >= hi) continue;
    if (u > v) std::swap(lo, hi);
    if (vertical) paths.push_back({1, x, lo, 0, hi - lo});
    else paths.push_back({1, lo, y, hi - lo, 0});
    end = std::max(lo, hi);
  }
}
void path(Paths &paths, Raw g, int tag, const GEOSPreparedGeometry *original = nullptr,
          std::span<const GridBank> banks = {}) {
  auto seq = GEOSGeom_getCoordSeq_r(ctx(), g);
  unsigned n = 0;
  check(seq && GEOSCoordSeq_getSize_r(ctx(), seq, &n), "coordinate sequence");
  vector<int32_t> row;
  row.reserve(2 * n + 1);
  row.push_back(tag);
  int x = 0, y = 0;
  for (unsigned i = 0; i < n; i++) {
    double lon, lat;
    GEOSCoordSeq_getXY_r(ctx(), seq, i, &lon, &lat);
    int a = e7(lon), b = e7(lat);
    if (i && x == a && y == b)
      continue;
    // An OSM correction may end on a working-cell cut when its neighbour
    // has no matching polygon. Close the fill but never stroke that cut.
    // Keep shores already present on the same meridian or parallel.
    if (i && original && onGrid(x, y, a, b)) {
      auto mid = take(GEOSGeom_createPointFromXY_r(
          ctx(), (double(x) + a) / 2e7, (double(y) + b) / 2e7));
      auto inside = GEOSPreparedContains_r(ctx(), original, mid.get());
      check(inside != 2, "shoreline grid crossing");
      if (inside) {
        if (row.size() >= 5) paths.push_back(std::move(row));
        drawBanks(paths, x, y, a, b, banks);
        row = {tag};
        x = y = 0;
      }
    }
    row.push_back(a - x);
    row.push_back(b - y);
    x = a;
    y = b;
  }
  if (row.size() >= (tag == 0 ? 3u : tag == 1 ? 5u : 9u))
    paths.push_back(std::move(row));
}
void append(Paths &paths, Raw g, int d) {
  each(g, [&](Raw p) {
    if (dim(p) != d)
      return;
    if (d != 2)
      path(paths, p, d);
    else {
      path(paths, GEOSGetExteriorRing_r(ctx(), p), 2);
      for (int i = 0; i < GEOSGetNumInteriorRings_r(ctx(), p); i++)
        path(paths, GEOSGetInteriorRingN_r(ctx(), p, i), 3);
    }
  });
}
struct Shape {
  Paths paths, edges;
  Box extent{180, 90, -180, -90};
};
void fragment(Shape &shape, Raw src, Box b, Raw frame) {
  if (type(src) == GEOS_GEOMETRYCOLLECTION || type(src) == GEOS_MULTIPOINT) {
    each(src, [&](Raw g) { fragment(shape, g, b, frame); });
    return;
  }
  int d = dim(src);
  auto box = extent(src);
  if (!touches(box, b) || (d == 0 && !owns(b, {box[0], box[1]})))
    return;
  bool inside =
      box[0] >= b[0] && box[1] >= b[1] && box[2] <= b[2] && box[3] <= b[3];
  Geo tmp;
  if (!inside)
    tmp = clip(src, frame);
  auto g = inside ? src : tmp.get();
  if (empty(g))
    return;
  auto before = shape.paths.size();
  if (d == 1)
    each(g, [&](Raw p) {
      if (dim(p) != 1)
        return;
      auto bb = extent(p);
      if (e7(bb[0]) != e7(b[2]) && e7(bb[1]) != e7(b[3]))
        path(shape.paths, p, 1);
    });
  else
    append(shape.paths, g, d);
  if (before == shape.paths.size())
    return;
  if (d == 2) {
    auto edges = boundary(src);
    if (!inside)
      edges = clip(edges.get(), frame);
    append(shape.edges, edges.get(), 1);
  }
  expand(shape.extent, extent(g));
}
// Adjacent tiles report the same west/south land intervals. Genuine coastline
// on the frame must be present on both sides with opposite land/water parity.
using Segment = pair<int, int>;
vector<Segment> intervals(const Paths &paths, int axis, int limit) {
  vector<Segment> parts;
  for (auto &p : paths) {
    int u = p[1 + axis], v = p[2 - axis];
    for (size_t j = 3; j < p.size(); j += 2) {
      int x = u + p[j + axis], y = v + p[j + 1 - axis];
      if (u == limit && x == limit && v != y)
        parts.emplace_back(std::min(v, y), std::max(v, y));
      u = x;
      v = y;
    }
  }
  std::sort(parts.begin(), parts.end());
  vector<Segment> out;
  for (auto &s : parts)
    if (out.empty() || out.back().second < s.first)
      out.push_back(s);
    else
      out.back().second = std::max(out.back().second, s.second);
  return out;
}
Bytes signature(vector<Segment> edges, int axis, int fixed) {
  set<int> toggles;
  for (auto [a, b] : edges)
    for (int i : {a, b})
      if (!toggles.erase(i))
        toggles.insert(i);
  vector<Geo> lines;
  auto point = [&](int v) -> XY {
    return !axis ? XY{double(fixed), double(v)} : XY{double(v), double(fixed)};
  };
  for (auto i = toggles.begin(); i != toggles.end();) {
    auto a = point(*i++), b = point(*i++);
    lines.push_back(line({a, b}));
  }
  auto g = lines.empty() ? take(GEOSGeom_createEmptyCollection_r(
                               ctx(), GEOS_GEOMETRYCOLLECTION))
           : lines.size() == 1
               ? std::move(lines.front())
               : collect(std::move(lines), GEOS_MULTILINESTRING);
  GEOSNormalize_r(ctx(), g.get());
  return wkb(g.get());
}
void signatures(J &edges, int lod, Box b, const Paths &land,
                const Paths &coast) {
  for (int i : {0, 2, 1, 3}) {
    int axis = i % 2, limit = e7(b[i]);
    auto real = intervals(coast, axis, limit),
         dry = intervals(land, axis, limit);
    if (i < 2)
      dry.insert(dry.end(), real.begin(), real.end());
    auto data = signature(dry, axis, limit),
         stroke = signature(real, axis, limit);
    data.insert(data.end(), stroke.begin(), stroke.end());
    std::array<int, 2> a{e7(b[0]), e7(b[1])}, z{e7(b[2]), e7(b[3])};
    a[axis] = z[axis] = limit;
    edges.push_back(J::array({lod, a, z, hash(data)}));
  }
}
// Fast proof of a partition on the encoded E7 grid. Orient all shells
// positively and holes negatively. Cancelling every internal directed edge
// leaves a constant coverage count throughout the cell. The area check fixes
// that count at one. Different noding falls back to an explicit GEOS overlay.
bool balanced(const Paths &land, const Paths &water, Box b) {
  struct Edge {
    Cell a, b;
    auto operator<=>(const Edge &) const = default;
  };
  vector<Edge> forward, reverse;
  for (auto paths : {&land, &water})
    for (auto &row : *paths) {
      Cell a{row[1], row[2]}, first = a;
      long double twice = 0;
      for (size_t j = 3; j < row.size(); j += 2) {
        Cell z{a[0] + row[j], a[1] + row[j + 1]};
        twice += int64_t(a[0] - first[0]) * (z[1] - first[1]) -
                 int64_t(z[0] - first[0]) * (a[1] - first[1]);
        a = z;
      }
      if (a != first || twice == 0)
        return false;
      bool flip = (twice < 0) != (row[0] == 3);
      for (size_t j = 3; j < row.size(); j += 2) {
        Cell z{a[0] + row[j], a[1] + row[j + 1]};
        if (!(a[0] == z[0] && (a[0] == e7(b[0]) || a[0] == e7(b[2]))) &&
            !(a[1] == z[1] && (a[1] == e7(b[1]) || a[1] == e7(b[3])))) {
          auto &v = ((a < z) != flip) ? forward : reverse;
          v.push_back({std::min(a, z), std::max(a, z)});
        }
        a = z;
      }
    }
  if (forward.size() != reverse.size())
    return false;
  std::sort(forward.begin(), forward.end());
  std::sort(reverse.begin(), reverse.end());
  return forward == reverse;
}
struct Pool {
  std::unordered_map<string, unsigned> index;
  J strings = J::array(), rows = J::array();
  unsigned intern(const string &s) {
    auto [i, inserted] = index.emplace(s, index.size());
    if (inserted)
      strings.push_back(s);
    return i->second;
  }
  void push(const string &id, const Component &c, const Paths &paths,
            const Paths &edges, const Object *o = nullptr, bool owner = false) {
    J tags = J::array(), point = nullptr;
    if (o) {
      for (auto &[k, v] : o->tags.items()) {
        auto key = intern(k);
        auto value = intern(v.get_ref<const string &>());
        tags.push_back({key, value});
      }
      point = J::array();
      for (double x : o->xy) {
        int low = int(floor(x * 4)) * 2500000;
        point.push_back(std::clamp(e7(x), low, low + 2499999));
      }
    }
    rows.push_back(J::array({id, intern(c.kind), c.attrs, std::move(tags),
                             c.links, o ? o->origin : J::array(), point, owner,
                             paths, edges, c.waterfront}));
  }
  Block finish(unsigned kind, unsigned lod, unsigned scale, Box b, int level) {
    unsigned count = rows.size();
    J v = J::array();
    v.push_back(std::move(strings));
    v.push_back(std::move(rows));
    auto raw = J::to_cbor(v);
    const osea::Limits limits;
    check(raw.size() <= (kind ? limits.blockBytes : limits.surfaceBytes),
          "raw section exceeds limit: " + std::to_string(raw.size()));
    auto bytes = compress(raw, level);
    check(bytes.size() <= limits.blockBytes, "compressed section exceeds 8 MiB");
    return {kind, lod, count, scale, b, raw.size(), std::move(bytes)};
  }
};
void put(Bytes &bytes, int64_t n, unsigned count = 4) {
  for (unsigned i = 0; i < count; i++)
    bytes.push_back(uint8_t(uint64_t(n) >> (8 * i)));
}
} // namespace
// Approach reuses the Full vertices. One decision per E7 point keeps a
// shoreline and both adjacent rings coincident, even in reverse traversal.
Bytes approachMask(const vector<osea::Feature> &features, Box b) {
  using P = osea::Point;
  auto key = [](P p) {
    return uint64_t(uint32_t(p.lonE7)) << 32 | uint32_t(p.latE7);
  };
  std::unordered_set<uint64_t> keep;
  auto retain = [&](P p) { keep.insert(key(p)); };
  auto selected = [&](P p) { return keep.contains(key(p)); };
  if (features.size() < 2)
    return {};
  auto surface = [&](const osea::Feature &f, bool simplify, Paths &rings) {
    vector<Geo> polygons;
    Geo shell;
    vector<Geo> holes;
    auto close = [&] {
      if (!shell)
        return;
      vector<GEOSGeometry *> raw;
      for (auto &h : holes)
        raw.push_back(h.release());
      holes.clear();
      polygons.push_back(take(GEOSGeom_createPolygon_r(
          ctx(), shell.release(), raw.data(), raw.size())));
    };
    for (auto &path : f.geometry) {
      vector<XY> pts;
      auto &row = rings.emplace_back(vector<int32_t>{int(path.kind)});
      int x = 0, y = 0;
      for (auto p : path.points)
        if (!simplify || selected(p)) {
          pts.push_back({p.lonE7 / 1e7, p.latE7 / 1e7});
          row.push_back(p.lonE7 - x);
          row.push_back(p.latE7 - y);
          x = p.lonE7;
          y = p.latE7;
        }
      if (path.kind == osea::Path::exterior) {
        close();
        shell = line(pts, true);
      } else
        holes.push_back(line(pts, true));
    }
    close();
    return collect(std::move(polygons), GEOS_MULTIPOLYGON);
  };
  // Simplify complementary polygons together. Preserve the entire outside
  // edge, plus the start and end of every path used by the line renderer.
  {
    vector<Geo> polygons;
    Paths original;
    for (auto &f : features) {
      polygons.push_back(surface(f, false, original));
      for (auto *paths : {&f.geometry, &f.realEdges})
        for (auto &path : *paths) {
          for (auto p : path.points)
            if (p.lonE7 == e7(b[0]) || p.lonE7 == e7(b[2]) ||
                p.latE7 == e7(b[1]) || p.latE7 == e7(b[3]))
              retain(p);
          retain(path.points.front());
          retain(path.points.back());
        }
    }
    if (!balanced(original, {}, b))
      return {};
    auto coverage = collect(std::move(polygons));
    Geo result(GEOSCoverageSimplifyVW_r(ctx(), coverage.get(), .000045, 1));
    if (!result)
      return {};
    Paths output;
    append(output, result.get(), 2);
    for (auto &path : output) {
      P p{};
      for (size_t j = 1; j < path.size(); j += 2) {
        p.lonE7 += path[j];
        p.latE7 += path[j + 1];
        retain(p);
      }
    }
    for (auto &f : features)
      for (auto &path : f.geometry)
        if (std::count_if(path.points.begin(), path.points.end(), selected) < 4)
          for (auto p : path.points)
            retain(p);
  }
  // Reinstating a path endpoint can make the new chain touch a nearby
  // bank. Restore the original vertices around that location, with a
  // bounded number of attempts. Check the partition again after each edit.
  for (int attempt = 0;; ++attempt) {
    Paths rings;
    double total = 0;
    Geo conflict;
    for (auto &f : features) {
      auto g = surface(f, true, rings);
      GEOSGeometry *location = nullptr;
      auto ok = GEOSisValidDetail_r(ctx(), g.get(), 0, nullptr, &location);
      conflict.reset(location);
      if (ok != 1) {
        if (!conflict || attempt == 3)
          return {};
        break;
      }
      total += area(g.get());
    }
    if (!conflict) {
      if (std::abs(total - area(rect(b).get())) > 1e-11 ||
          !balanced(rings, {}, b))
        return {};
      break;
    }
    double x, y;
    if (!GEOSGeomGetX_r(ctx(), conflict.get(), &x) ||
        !GEOSGeomGetY_r(ctx(), conflict.get(), &y))
      return {};
    auto before = keep.size();
    for (auto &f : features)
      for (auto &path : f.geometry)
        for (auto p : path.points)
          if (std::abs(p.lonE7 - e7(x)) <= 20000 &&
              std::abs(p.latE7 - e7(y)) <= 20000)
            retain(p);
    if (keep.size() == before)
      return {};
  }
  Bytes mask;
  size_t count = 0, removed = 0;
  for (auto &f : features)
    for (auto *paths : {&f.geometry, &f.realEdges})
      for (auto &path : *paths)
        for (auto p : path.points) {
          if (count % 8 == 0)
            mask.push_back(0);
          if (selected(p))
            mask.back() |= 1u << (count % 8);
          else
            ++removed;
          ++count;
        }
  if (!removed)
    return {};
  return mask;
}
Block surfaceBlock(Raw src, Box b, const string &id, unsigned i, int level,
                   bool deep, J *seams, Raw originalLand,
                   std::span<const GridBank> banks, int32_t grid) {
  auto frame = rect(b);
  // Round the shoreline before cutting it, so land and water share every
  // vertex and neither gains a sliver or a crossing. Rounding can bend a long
  // edge around a nearby vertex, and then the other side has to follow. If
  // they never agree, cut the original shoreline. The encoder keeps exact
  // vertices for it.
  Geo rounded, dry, wet;
  Paths land, water, edges;
  const Raw original = src;
  double step = grid / 1e7;
  auto partition = [&] {
    land.clear();
    water.clear();
    append(land, dry.get(), 2);
    append(water, wet.get(), 2);
    return valid(dry.get()) && valid(wet.get()) &&
           std::abs(area(dry.get()) + area(wet.get()) - area(frame.get())) <
               1e-11 * std::max(1., area(frame.get())) &&
           (balanced(land, water, b) ||
            area(clip(dry.get(), wet.get()).get()) < 1e-11);
  };
  auto cut = [&](Raw a, Raw mask) {
    return surface(take(GEOSDifferencePrec_r(ctx(), a, mask, step)));
  };
  auto divide = [&] {
    dry = surface(polygonal(take(GEOSIntersectionPrec_r(ctx(), src, frame.get(), step)).get()));
    wet = cut(frame.get(), dry.get());
  };
  bool agreed = false;
  if (grid > 1 && !empty(src)) {
    rounded = surface(take(GEOSGeom_setPrecision_r(ctx(), src, step, 0)));
    src = rounded.get();
    divide();
    for (int attempt = 0; !(agreed = partition()) && attempt < 4; ++attempt) {
      dry = cut(frame.get(), wet.get());
      wet = cut(frame.get(), dry.get());
    }
  }
  if (!agreed) {
    src = original;
    step = 1e-7;
    divide();
    check(partition(), "surface partition");
  }
  if (!empty(src)) {
    auto coast = take(GEOSIntersectionPrec_r(ctx(), boundary(src).get(), frame.get(), step));
    auto release = [](auto *p) { GEOSPreparedGeom_destroy_r(ctx(), p); };
    std::unique_ptr<const GEOSPreparedGeometry, decltype(release)> uncorrected(
        originalLand ? GEOSPrepare_r(ctx(), originalLand) : nullptr, release);
    check(!originalLand || uncorrected, "prepare original shoreline");

    each(coast.get(), [&](Raw p) {
      if (dim(p) == 1) path(edges, p, 1, uncorrected.get(), banks);
    });
  }
  if (seams) signatures(*seams, i, b, land, edges);
  Pool data;
  if (!land.empty())
    data.push(id + "/LandArea", {"LandArea", ""}, land, edges);
  if (!water.empty())
    data.push(id + "/UnsurveyedArea",
              {"UnsurveyedArea", "", {{"osea:reducePattern", deep}}}, water,
              land.empty() ? edges : Paths{});
  return data.finish(0, i, 0, b, level);
}
// The private working format keeps its uncompressed 36-byte directory.
Bytes encodeSections(Box b, const vector<Block> &sections, size_t &raw) {
  Bytes bytes{'O', 'S', 'E', 'A', 1, 0, 1, 0};
  for (double x : b)
    put(bytes, e7(x));
  put(bytes, sections.size());
  size_t offset = 28 + 36 * sections.size();
  for (auto &block : sections) {
    put(bytes, block.kind, 1);
    put(bytes, block.lod, 1);
    put(bytes, block.count, 2);
    put(bytes, block.scale);
    for (double x : block.bounds)
      put(bytes, e7(x));
    put(bytes, offset);
    put(bytes, block.compressed.size());
    put(bytes, block.size);
    raw += block.size;
    offset += block.compressed.size();
  }
  bytes.reserve(offset);
  for (auto &block : sections)
    bytes.insert(bytes.end(), block.compressed.begin(), block.compressed.end());
  return bytes;
}
Bytes encodeChart(Box b, const vector<Block> &blocks, unsigned views, bool shared) {
  vector<osea::source::DirectoryEntry> entries;
  size_t size = 0;
  for (auto &block : blocks) {
    entries.push_back({block.count, block.scale, block.localScale ? block.localScale : block.scale,
                       block.layers, block.bounds, block.coreBytes, block.coreRaw,
                       unsigned(block.compressed.size() - block.coreBytes), block.infoRaw});
    size += block.compressed.size();
  }
  const auto directory = osea::source::encodeDirectory(entries, b);
  const auto packed = osea::source::compressFrame(directory, 19);
  Bytes bytes{'O', 'S', 'E', 'A', 7, 0, uint8_t(views), uint8_t(shared)};
  for (double x : b) put(bytes, e7(x));
  put(bytes, blocks.size());
  put(bytes, packed.size());
  put(bytes, directory.size());
  bytes.insert(bytes.end(), packed.begin(), packed.end());
  bytes.reserve(bytes.size() + size);
  for (auto &block : blocks)
    bytes.insert(bytes.end(), block.compressed.begin(), block.compressed.end());
  return bytes;
}
Result encode(Box b, const Levels &levels, const vector<Feature> &features,
              bool deep, const File &out, int level) {
  Result result;
  result.edges = J::array();
  auto frame = rect(b);
  string id = tileId(b);
  vector<Block> sections;
  check(levels.size() == broadLevels.size() + 1, "missing OSMSHP level");
  // The working directory has one slot per view. The two detail slots
  // share the same resolved Full geometry and its encoded edge evidence.
  for (unsigned i = 0; i < osea::bands.size(); i++) {
    auto &src = levels[std::min<size_t>(i, levels.size() - 1)];
    // Level only occurs in the directory and edge evidence, never in
    // the frame payload. Reuse verified bytes for identical surfaces.
    int same = -1;
    for (unsigned j = 0; j < i; ++j)
      if (GEOSEqualsExact_r(ctx(), src.get(), levels[j].get(), 0) == 1) {
        same = j;
        break;
      }
    if (same >= 0) {
      auto block = sections.at(same);
      block.lod = i;
      sections.push_back(std::move(block));
      for (int k = 0; k < 4; ++k) {
        J edge = result.edges.at(4 * same + k);
        edge[0] = i;
        result.edges.push_back(std::move(edge));
      }
      continue;
    }
    sections.push_back(surfaceBlock(src.get(), b, id, i, level, deep, &result.edges));
  }
  vector<const Feature *> order;
  for (auto &f : features)
    order.push_back(&f);
  std::sort(order.begin(), order.end(), [](auto *a, auto *b) {
    if (a->component.scale != b->component.scale)
      return a->component.scale > b->component.scale;
    // Homogeneous blocks share tag keys and class-specific attributes.
    // Keep coordinates ordered within each class and the same 64-row cap.
    if (a->component.kind != b->component.kind)
      return a->component.kind < b->component.kind;
    if (a->source->xy != b->source->xy)
      return a->source->xy < b->source->xy;
    return a->id < b->id;
  });
  Box display = b, extent{180, 90, -180, -90};
  Pool pool;
  unsigned scale = 0, count = 0;
  auto flush = [&]() {
    if (!pool.rows.empty())
      sections.push_back(pool.finish(1, 0, scale, extent, level));
    pool = Pool{};
    extent = {180, 90, -180, -90};
  };
  Shape shape;
  J limitLabels = J::array();
  const Object *last = nullptr;
  for (auto f : order) {
    auto &o = *f->source;
    if (last != &o) {
      shape = Shape{};
      fragment(shape, o.geometry.get(), b, frame.get());
      last = &o;
    }
    if (shape.paths.empty())
      continue;
    if (scale != unsigned(f->component.scale) || pool.rows.size() == 64) {
      flush();
      scale = f->component.scale;
    }
    double dy =
        (f->component.kind.starts_with("Light") ? std::max(1., o.reach) : .12) /
        60;
    auto bb =
        pad(shape.extent, dy / std::max(.1, cos(o.xy[1] * .01745329252)), dy);
    expand(extent, bb);
    expand(display, bb);
    bool owner = f->primary && owns(b, o.xy);
    if (owner && one(f->component.kind, {"Road", "Railway"})) {
      auto point = take(GEOSGeom_createPointFromXY_r(ctx(), o.xy[0], o.xy[1]));
      auto present =
          GEOSDistanceWithin_r(ctx(), point.get(), o.geometry.get(), 1e-7);
      check(present != 2, "road anchor");
      owner = present;
    }
    pool.push(f->id, f->component, shape.paths, shape.edges, &o, owner);
    // Regional extracts can hold different parts of one limit, and each part
    // has its own label point. The publisher settles which cell labels it.
    if (owner && limitClass(f->component.kind))
      limitLabels.push_back(f->id);
    ++count;
  }
  flush();
  auto bytes = encodeSections(b, sections, result.raw);
  auto name = id + ".osea";
  auto file = out / name;
  save(file, bytes);
  auto sha = hash(bytes);
  osea::source::verify({file, 0, bytes.size(), sha, name, b, display});
  result.tile = {{"id", name},
                 {"bounds", b},
                 {"display", display},
                 {"sha256", sha},
                 {"length", bytes.size()},
                 {"features", count},
                 {"region", id},
                 {"state", "available"},
                 {"reducePattern", deep}};
  if (!limitLabels.empty())
    result.tile["limitLabels"] = std::move(limitLabels);
  return result;
}
namespace {
// Read a single exterior followed by its holes, preserving their E7 grid.
Geo pathPolygon(std::span<const osea::Path> rings) {
  auto ring = [](const osea::Path &p) {
    vector<XY> pts;
    pts.reserve(p.points.size());
    for (auto &v : p.points) pts.push_back({v.lonE7 / 1e7, v.latE7 / 1e7});
    check(pts.size() >= 4 && pts.front() == pts.back(), "short surface ring");
    return line(pts, true);
  };
  check(rings.front().kind == osea::Path::exterior, "missing exterior");
  auto shell = ring(rings.front());
  vector<Geo> holes;
  for (auto &p : rings.subspan(1)) {
    check(p.kind == osea::Path::hole, "bad surface hole");
    holes.push_back(ring(p));
  }
  vector<GEOSGeometry *> raw;
  for (auto &hole : holes) raw.push_back(hole.release());
  return take(GEOSGeom_createPolygon_r(ctx(), shell.release(), raw.data(), raw.size()));
}
void polygons(std::span<const osea::Path> paths, const auto &visit) {
  for (size_t i = 0; i < paths.size();) {
    size_t first = i++;
    if (paths[first].kind < osea::Path::exterior) continue;
    while (i < paths.size() && paths[i].kind == osea::Path::hole) ++i;
    visit(paths.subspan(first, i - first));
  }
}
} // namespace
void attest(const osea::Tile &tile, J &edges) {
  for (unsigned i = 0; i < 5; ++i) {
    Paths land, coast;
    vector<Geo> areas;
    double total = 0;
    osea::source::Query q;
    q.level = i;
    q.features = false;
    osea::source::read(tile, q, [&](osea::Feature &&f) {
      check(one(f.type, {"LandArea", "UnsurveyedArea"}), "bad surface");
      polygons(f.geometry, [&](auto rings) {
        auto g = pathPolygon(rings);
        total += area(g.get());
        areas.push_back(std::move(g));
      });
      auto delta = [](auto &p) {
        vector<int32_t> d{int(p.kind)};
        int x = 0, y = 0;
        for (auto &v : p.points) {
          d.push_back(v.lonE7 - x);
          d.push_back(v.latE7 - y);
          x = v.lonE7;
          y = v.latE7;
        }
        return d;
      };
      for (auto &p : f.geometry) {
        check(p.kind >= osea::Path::exterior, "bad surface path");
        if (f.type == "LandArea")
          land.push_back(delta(p));
      }
      for (auto &p : f.realEdges)
        coast.push_back(delta(p));
    });
    auto frame = rect(tile.bounds);
    auto all = dissolve(std::move(areas));
    check(std::abs(total - area(frame.get())) < 1e-11 &&
              GEOSEquals_r(ctx(), all.get(), frame.get()) == 1,
          "surface partition");
    signatures(edges, i, tile.bounds, land, coast);
  }
}
} // namespace chart

namespace chart {
namespace {
Paths deltas(const vector<osea::Path> &source);
bool sound(const vector<osea::Path> &paths) {
  vector<Geo> parts;
  polygons(paths, [&](auto rings) { parts.push_back(pathPolygon(rings)); });
  return parts.empty() || valid(collect(std::move(parts), GEOS_MULTIPOLYGON).get());
}
Paths deltas(const vector<osea::Path> &source) {
  Paths result;
  for (auto &path : source) {
    auto &row = result.emplace_back();
    row.reserve(1 + 2 * path.points.size());
    row.push_back(int(path.kind));
    int x = 0, y = 0;
    for (auto p : path.points) {
      row.push_back(p.lonE7 - x);
      row.push_back(p.latE7 - y);
      x = p.lonE7;
      y = p.latE7;
    }
  }
  return result;
}

// Limit corrections to actual water polygons, independent of label SCAMIN.
// A route, light sector or river axis alone must never cut through land.
void collectWater(const vector<osea::Path> &paths, vector<Geo> &areas) {
  constexpr double minimum = 8 * waterTolerance[2] * waterTolerance[2];
  polygons(paths, [&](auto rings) {
    // Reject small ponds without allocating GEOS geometries for every ring.
    auto &points = rings.front().points;
    double twice = 0;
    for (size_t i = 1; i < points.size(); ++i)
      twice += double(points[i].lonE7 - points[i - 1].lonE7) *
               (double(points[i].latE7) + points[i - 1].latE7);
    if (std::abs(twice) >= 2e14 * minimum)
      areas.push_back(polygonal(pathPolygon(rings).get()));
  });
}

// Intersect mapped areas with the verified Full water mask before reducing
// them. This retains explicit islands, including ones supplied separately
// from a lake or river relation. Dissolve shared cell cuts before rendering.
void regionalWater(const osea::Tile &tile, vector<Geo> areas, PassageCell &entry) {
  if (areas.empty()) return;
  auto mapped = surface(dissolve(std::move(areas)));
  osea::source::Query q;
  q.features = false;
  q.level = osea::bands.back().surface;
  osea::source::read(tile, q, [&](osea::Feature &&f) {
    // Depending on the partition, either surface can own the shore.
    for (auto &edge : f.realEdges) {
      for (size_t i = 1; i < edge.points.size(); ++i) {
        auto [x, y] = edge.points[i - 1];
        auto [a, b] = edge.points[i];
        if (!onGrid(x, y, a, b)) continue;
        if (x == a)
          entry.banks.push_back({true, x, std::min(y, b), std::max(y, b)});
        else
          entry.banks.push_back({false, y, std::min(x, a), std::max(x, a)});
      }
    }
    if (f.type != "UnsurveyedArea") return;
    vector<Geo> wet;
    polygons(f.geometry, [&](auto rings) { wet.push_back(pathPolygon(rings)); });
    auto full = collect(std::move(wet), GEOS_MULTIPOLYGON);
    auto resolved = clip(mapped.get(), full.get());
    for (size_t i = 0; i < waterTolerance.size(); ++i) {
      auto tolerance = waterTolerance[i];
      vector<Geo> parts;
      each(resolved.get(), [&](Raw g) {
        if (dim(g) == 2 && area(g) >= 8 * tolerance * tolerance)
          parts.push_back(clone(g));
      });
      if (parts.empty()) continue;
      auto mask = collect(std::move(parts), GEOS_MULTIPOLYGON);
      // Simplify adjacent rings together. GEOS 3.12 can move a hole
      // outside its shell when simplifying an entire MultiPolygon with
      // the line-based simplifier. Never turn such a hole into water by
      // running MakeValid on the reduced shape.
      Geo simple(GEOSCoverageSimplifyVW_r(ctx(), mask.get(), tolerance / 4, 0));
      if (simple && !empty(simple.get()) && valid(simple.get()))
        entry.water[i] = wkb(simple.get());
      else
        entry.water[i] = wkb(mask.get());
    }
  });
}

// Reduce the outlines of water, named islands and seas at Coastal scale too.
// The surface draws their shore. A single vertex
// decision applies to fill and stroke. Pin cuts and all path endpoints.
bool coastalArea(osea::Feature &f) {
  using P = osea::Point;
  vector<Geo> parts;
  polygons(f.geometry,
           [&](auto rings) { parts.push_back(pathPolygon(rings)); });
  if (parts.empty())
    return false;
  auto full = collect(std::move(parts), GEOS_MULTIPOLYGON);
  if (!valid(full.get()))
    return false;
  Geo simple(
      GEOSCoverageSimplifyVW_r(ctx(), full.get(), waterTolerance[2] / 4, 0));
  if (!simple || !valid(simple.get()))
    return false;
  auto key = [](P p) {
    return uint64_t(uint32_t(p.lonE7)) << 32 | uint32_t(p.latE7);
  };
  std::unordered_set<uint64_t> keep;
  Paths output;
  append(output, simple.get(), 2);
  for (auto &path : output) {
    P p{};
    for (size_t i = 1; i < path.size(); i += 2) {
      p.lonE7 += path[i];
      p.latE7 += path[i + 1];
      keep.insert(key(p));
    }
  }
  for (auto *paths : {&f.geometry, &f.realEdges})
    for (auto &path : *paths) {
      keep.insert(key(path.points.front()));
      keep.insert(key(path.points.back()));
    }
  auto rings = f.geometry, edges = f.realEdges;
  bool changed = false;
  for (auto *paths : {&rings, &edges})
    for (auto &path : *paths) {
      if (paths == &rings && path.kind < osea::Path::exterior)
        continue;
      changed |= std::erase_if(path.points, [&](P p) {
                   return p.lonE7 % 2500000 && p.latE7 % 2500000 &&
                          !keep.contains(key(p));
                 }) != 0;
      if (path.points.size() < (paths == &rings ? 4u : 2u))
        return false;
    }
  if (!changed)
    return false;
  vector<Geo> reduced;
  polygons(rings, [&](auto group) { reduced.push_back(pathPolygon(group)); });
  if (!valid(collect(std::move(reduced), GEOS_MULTIPOLYGON).get()))
    return false;
  f.geometry.swap(rings);
  f.realEdges.swap(edges);
  return true;
}

} // namespace
// Rounding can pinch a narrow inlet shut or fold a small ring. Whatever stops
// being a valid area keeps its exact vertices. Land and water move together,
// because each is the other's outline.
Bytes placeBlock(vector<osea::Feature> &rows, const Block &block, Box tile, bool approach) {
  if (block.kind) {
    for (auto &f : rows) {
      const bool area = std::ranges::any_of(f.geometry, [](auto &p) { return p.kind >= osea::Path::exterior; });
      if (!area) {
        osea::source::snap(f, block.grid, tile);
        continue;
      }
      auto geometry = f.geometry, edges = f.realEdges;
      osea::source::snap(f, block.grid, tile);
      if (f.geometry != geometry && !sound(f.geometry)) {
        f.geometry = std::move(geometry);
        f.realEdges = std::move(edges);
      }
    }
    return {};
  }
  auto placed = rows;
  Paths rings;
  bool intact = true;
  for (auto &f : placed) {
    osea::source::snap(f, block.grid, tile);
    intact = intact && sound(f.geometry);
    for (auto &row : deltas(f.geometry)) rings.push_back(std::move(row));
  }
  if (intact && balanced(rings, {}, tile)) rows = std::move(placed);
  return approach ? approachMask(rows, tile) : Bytes{};
}
namespace {
// A working frame may contain a channel, roads and a local buoy at the
// same scale. Move only qualifying rows and never append a second copy.
void promote(Block &&block, unsigned band, vector<Block> &out,
             const DetailVisitor &observe, vector<Geo> &areas) {
  auto floor = observe ? 0 : osea::bands.at(band - 1).floor;
  if (!block.kind) {
    out.push_back(std::move(block));
    return;
  }
  vector<osea::Feature> paths;
  auto data = osea::source::unpack(block, paths);
  auto &strings = data.at(0);
  auto &rows = data.at(1);
  auto get = [&](const J &i) -> const string & {
    return strings.at(i.get<unsigned>()).get_ref<const string &>();
  };
  bool reduced = false;
  map<unsigned, vector<size_t>> groups;
  for (size_t i = 0; i < rows.size(); ++i) {
    const auto &row = rows[i];
    const auto &kind = get(row.at(1));
    // Skip ordinary context only after identifying its type. Even the
    // lowest visibility frames can also contain a short navigation line.
    bool hidden = block.scale <= floor && one(kind, {"Building", "Road", "Railway"});
    if (hidden)
      continue;
    J tags = J::object();
    for (auto &kv : row.at(3)) tags[get(kv.at(0))] = get(kv.at(1));
    if (band == 3 && water(tags))
      collectWater(paths[i].geometry, areas);
    if (observe) {
      bool context =
          row.at(4).empty() &&
          row.at(10).get<bool>();
      observe(row.at(0).get_ref<const string &>(), kind, tags, context,
              paths[i].geometry);
    }
    unsigned scale = passageScale(kind, tags, block.scale);
    if (scale > floor) {
      if (band == 3 && (water(tags) || one(kind, {"LandArea", "SeaAreaNamedWaterArea"})))
        reduced |= coastalArea(paths[i]);
      groups[scale].push_back(i);
    }
  }
  if (groups.empty()) return;
  if (!reduced && groups.size() == 1 && groups.begin()->first == block.scale) {
    out.push_back(std::move(block));
    return;
  }
  for (auto &[scale, indices] : groups) {
    Pool pool;
    for (auto i : indices) {
      auto &row = rows[i];
      row.at(1) = pool.intern(get(row.at(1)));
      for (auto &kv : row.at(3))
        for (auto &v : kv) v = pool.intern(get(v));
      if (scale != block.scale) {
        row.at(2)["scaleMinimum"] = scale;
      }
      row.at(8) = deltas(paths[i].geometry);
      row.at(9) = deltas(paths[i].realEdges);
      pool.rows.push_back(std::move(row));
    }
    out.push_back(pool.finish(1, 0, scale, block.bounds, 6));
    out.back().localScale = block.scale;
  }
}
} // namespace

PassageCell selectPassage(const osea::Tile &tile, unsigned band,
                          vector<Block> &out, const DetailVisitor &observe) {
  vector<Block> input;
  osea::source::select(tile, band, input);
  vector<Geo> areas;
  PassageCell entry;
  if (band == 3) entry.scales.reserve(input.size());
  for (auto &block : input) {
    auto first = out.size();
    promote(std::move(block), band, out, observe, areas);
    // promote emits its scale groups in ascending order. Coastal selection
    // reads every thematic frame and none of the working surface frames.
    if (band == 3)
      entry.scales.push_back(first == out.size() ? 0 : out.back().scale);
  }
  regionalWater(tile, std::move(areas), entry);
  return entry;
}

// Keep clipped routes and their genuine boundaries. A named body of water
// supplies a label or a mapped axis, never an inferred shipping lane.
void regionalNames(const vector<const osea::Tile *> &cells, Box b,
                   unsigned band, const Geography &geography,
                   const PassageIndex &passage, const Muted &muted,
                   vector<Block> &blocks) {
  const unsigned floor = osea::bands.at(band - 1).floor;
  map<unsigned, Pool> pools;
  map<unsigned, Box> extents;
  auto push = [&](const string &id, const Component &c, const Paths &paths,
                  const Object &o, bool owner, Box reach, const Paths &edges) {
    unsigned scale = c.attrs.at("scaleMinimum");
    auto &pool = pools[scale];
    if (pool.rows.empty()) extents[scale] = reach;
    else expand(extents[scale], reach);
    pool.push(id, c, paths, edges, &o, owner);
    if (pool.rows.size() == 64) {
      blocks.push_back(pool.finish(1, 0, scale, extents.at(scale), 5));
      pool = Pool{};
    }
  };
  set<string> ids;
  // Match before a pool is flushed. The OSM label keeps its own name,
  // provenance and geometry, and the broader of the two visibility ranges.
  map<string, vector<const Reference *>> labels;
  vector<const Reference *> references;
  set<const Reference *> matched;
  for (const auto &r : geography) {
    const auto &o = r.object;
    if (unsigned(r.component.scale) <= floor || !touches(o.box, b)) continue;
    if (r.label) {
      if (!owns(b, o.xy)) continue;
      for (auto key : {"name", "wikidata"})
        if (!str(o.tags, key).empty()) labels[str(o.tags, key)].push_back(&r);
    }
    references.push_back(&r);
  }
  auto match = [&](const J &tags, XY xy, unsigned scale, const string &kind) {
    for (auto key : {"name", "name:en", "wikidata"}) {
      auto it = labels.find(str(tags, key));
      if (it == labels.end()) continue;
      for (auto *r : it->second) {
        const auto &p = r->object.xy;
        if (str(tags, "wikidata").empty() ||
            str(tags, "wikidata") != str(r->object.tags, "wikidata")) {
          if (r->component.kind != kind || std::hypot(p[0] - xy[0], p[1] - xy[1]) >= .25)
            continue;
        }
        matched.insert(r);
        scale = std::max(scale, unsigned(r->component.scale));
      }
    }
    return scale;
  };
  // A limit crosses many working cells. Join its fragments again so that
  // its dashes run on and its vertices suit the band.
  struct Limit {
    Component component;
    Object object;
    bool owner = false;
    vector<Geo> lines;
  };
  map<string, Limit> limits;
  osea::source::Query query;
  query.surfaces = false;
  query.scale = floor + 1;
  for (auto cell : cells) {
    query.passageScales = passage.at(cell->bounds).scales;
    osea::source::read(*cell, query, [&](osea::Feature &&f) {
      if (!f.anchor) return;
      unsigned prev = f.attributes.at("scaleMinimum");
      unsigned scale = passageScale(f.type, f.source, prev);
      if (scale <= floor) return;
      // Equipment and structure share source tags and an anchor. Retain
      // both ends of the links, including radar and fog-signal components.
      bool light = lightScale(f.source) != 0;
      bool route = shippingRoute(f.type) || one(f.type, {"Fairway", "NavigationLine"});
      bool river = one(f.type, {"River", "Canal", "Tideway"});
      if (limitClass(f.type)) {
        auto &limit = limits[f.id];
        for (auto &p : f.geometry) {
          vector<XY> points;
          for (auto v : p.points) points.push_back({v.lonE7 / 1e7, v.latE7 / 1e7});
          if (p.kind == osea::Path::line && points.size() > 1)
            limit.lines.push_back(line(points));
        }
        XY xy{f.anchor->lonE7 / 1e7, f.anchor->latE7 / 1e7};
        // Keep the label point of the cell that owns it.
        const bool labelled = f.ownsSymbol && owns(b, xy) &&
                              !muted.contains(cell->bounds, f.id);
        if (labelled || !limit.owner) limit.object.xy = xy;
        limit.owner |= labelled;
        limit.object.tags = std::move(f.source);
        limit.object.origin = std::move(f.provenance);
        limit.component = {f.type, "", std::move(f.attributes)};
        limit.component.attrs["scaleMinimum"] = scale;
        return;
      }
      if (!river && !light && !route &&
          !one(f.type, {"LandArea", "IslandGroup", "SeaAreaNamedWaterArea",
                        "LandRegion", "Lake", "BuiltUpArea"})) return;
      XY xy{f.anchor->lonE7 / 1e7, f.anchor->latE7 / 1e7};
      bool owner = f.ownsSymbol && owns(b, xy);
      Paths paths, edges;
      if (route) {
        paths = deltas(f.geometry);
        edges = deltas(f.realEdges);
      } else if (river) {
        for (auto &p : f.geometry)
          if (p.kind == osea::Path::line) paths.push_back(deltas({p}).front());
      }
      if (paths.empty()) {
        if ((!owner && !(light && owns(cell->bounds, xy))) ||
            !owns(b, xy) || !ids.insert(f.id).second) return;
        paths = {{0, f.anchor->lonE7, f.anchor->latE7}};
      }
      if (owner && !route && !light) scale = match(f.source, xy, scale, f.type);
      Object o;
      o.tags = std::move(f.source);
      o.origin = std::move(f.provenance);
      o.xy = xy;
      Component c{f.type, "", std::move(f.attributes)};
      c.attrs["scaleMinimum"] = scale;
      if (light || route)
        for (auto &link : f.associations) c.links.push_back({link.type, link.target});
      push(f.id, c, paths, o, owner, light ? cell->display : b, edges);
    });
  }
  auto frame = rect(b);
  const double tolerance = broadTolerance.at(band - 1);
  for (auto &[id, limit] : limits) {
    if (limit.lines.empty()) continue;
    auto merged = take(GEOSLineMerge_r(
        ctx(), collect(std::move(limit.lines), GEOS_MULTILINESTRING).get()));
    auto simple = take(GEOSSimplify_r(ctx(), merged.get(), tolerance));
    Shape shape;
    fragment(shape, simple.get(), b, frame.get());
    if (!shape.paths.empty())
      push(id, limit.component, shape.paths, limit.object, limit.owner, b, {});
  }
  // Among matching supplemental labels, keep the broadest first.
  std::stable_sort(references.begin(), references.end(), [](auto *a, auto *z) {
    return a->component.scale > z->component.scale;
  });
  for (auto *r : references) {
    if (matched.contains(r)) continue;
    const auto &o = r->object;
    bool label = r->label;
    if (label) match(o.tags, o.xy, r->component.scale, r->component.kind);
    Shape shape;
    fragment(shape, fromWkb(r->shape).get(), b, frame.get());
    if (!shape.paths.empty()) push(o.key, r->component, shape.paths, o, label, b, {});
  }
  for (auto &[scale, pool] : pools)
    if (!pool.rows.empty())
      blocks.push_back(pool.finish(1, 0, scale, extents.at(scale), 5));
}
} // namespace chart
