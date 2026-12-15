#include "native.hpp"
namespace chart {
namespace {
using Paths = vector<vector<int32_t>>;
void path(Paths &paths, Raw g, int tag) {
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
struct Block {
  unsigned kind, lod, count, scale;
  Box bounds;
  size_t size;
  Bytes compressed;
};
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
                             paths, edges, c.reason}));
  }
  Block finish(unsigned kind, unsigned lod, unsigned scale, Box b, int level) {
    unsigned count = rows.size();
    J v = J::array();
    v.push_back(std::move(strings));
    v.push_back(std::move(rows));
    auto raw = J::to_cbor(v);
    check(raw.size() <= 8u << 20, "raw section exceeds 8 MiB");
    auto bytes = compress(raw, level);
    check(bytes.size() <= 8u << 20, "compressed section exceeds 8 MiB");
    return {kind, lod, count, scale, b, raw.size(), std::move(bytes)};
  }
};
void put(Bytes &bytes, int64_t n, unsigned count = 4) {
  for (unsigned i = 0; i < count; i++)
    bytes.push_back(uint8_t(uint64_t(n) >> (8 * i)));
}
} // namespace
Result encode(Box b, const Levels &levels, const vector<Feature> &features,
              bool deep, const File &out, int level) {
  Result result;
  result.edges = J::array();
  auto frame = rect(b);
  string id = tileId(b);
  vector<Block> sections;
  check(levels.size() == 5, "missing OSMSHP level");
  for (unsigned i = 0; i < 5; i++) {
    auto &src = levels[i];
    auto dry = polygonal(clip(src.get(), frame.get()).get());
    auto wet = minus(frame.get(), dry.get());
    check(valid(dry.get()) && valid(wet.get()) &&
              std::abs(area(dry.get()) + area(wet.get()) - area(frame.get())) <
                  1e-11 &&
              area(clip(dry.get(), wet.get()).get()) < 1e-11,
          "surface partition");
    Paths land, water, edges;
    append(land, dry.get(), 2);
    append(water, wet.get(), 2);
    if (!empty(src.get()))
      append(edges, clip(boundary(src.get()).get(), frame.get()).get(), 1);
    signatures(result.edges, i, b, land, edges);
    Pool data;
    if (!land.empty())
      data.push(id + "/LandArea", {"LandArea", ""}, land, edges);
    if (!water.empty())
      data.push(id + "/UnsurveyedArea",
                {"UnsurveyedArea", "", {{"osea:reducePattern", deep}}}, water,
                land.empty() ? edges : Paths{});
    sections.push_back(data.finish(0, i, 0, b, level));
  }
  vector<const Feature *> order;
  for (auto &f : features)
    order.push_back(&f);
  std::sort(order.begin(), order.end(), [](auto *a, auto *b) {
    if (a->component.scale != b->component.scale)
      return a->component.scale > b->component.scale;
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
    pool.push(f->id, f->component, shape.paths, shape.edges, &o,
              f->primary && owns(b, o.xy));
    ++count;
  }
  flush();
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
    result.raw += block.size;
    offset += block.compressed.size();
  }
  bytes.reserve(offset);
  for (auto &block : sections)
    bytes.insert(bytes.end(), block.compressed.begin(), block.compressed.end());
  auto name = id + ".osea";
  auto file = out / name;
  save(file, bytes);
  auto sha = hash(bytes);
  osea::verify({file, 0, bytes.size(), sha, name, b, display});
  result.tile = {{"id", name},
                 {"bounds", b},
                 {"display", display},
                 {"sha256", sha},
                 {"length", bytes.size()},
                 {"features", count},
                 {"region", id},
                 {"state", "available"},
                 {"reducePattern", deep}};
  return result;
}
} // namespace chart
