// Copyright (c) 2026 Mikhail Grushinskiy
#include "buildings.hpp"
#include <bit>
#include <cstring>
#include <fcntl.h>
#include <osmium/io/gzip_compression.hpp>
#include <osmium/io/pbf_input.hpp>
#include <osmium/io/reader.hpp>
#include <osmium/io/xml_input.hpp>
#include <osmium/visitor.hpp>
#include <sys/mman.h>
#include <unistd.h>
#include <zstd.h>

namespace chart {
namespace {
// Pack the ordered regional stream in fixed blocks (10 bytes per node)
// without capacity growth or a heap allocation for every sparse ID page.
// The small unordered fixture/overlap path elects revisions before indexing.
struct Locations {
  struct Block {
    uint16_t id[65536];
    int32_t lon[65536], lat[65536];
  };
  struct Page {
    uint32_t begin = 0, end = 0;
  };
  bool sorted;
  uint32_t count = 0;
  uint64_t last = 0;
  std::unordered_map<uint64_t, Page> pages;
  vector<std::unique_ptr<Block>> blocks;
  std::unordered_map<uint64_t, osmium::Location> sparse;
  explicit Locations(bool ordered) : sorted(ordered) {}
  void add(uint64_t id, osmium::Location loc) {
    if (!sorted) {
      sparse.emplace(id, loc);
      return;
    }
    if (id <= last || count == UINT32_MAX)
      throw std::runtime_error("invalid sorted node stream");
    last = id;
    auto &page = pages[id >> 12];
    if (!page.end)
      page.begin = count;
    uint16_t slot = count;
    if (!slot)
      blocks.push_back(std::make_unique_for_overwrite<Block>());
    auto &block = *blocks.back();
    block.id[slot] = id & 4095;
    block.lon[slot] = loc.x();
    block.lat[slot] = loc.y();
    page.end = ++count;
  }
  bool get(uint64_t id, XY &pos) const {
    if (!sorted) {
      auto i = sparse.find(id);
      if (i == sparse.end())
        return false;
      pos = {i->second.lon(), i->second.lat()};
      return true;
    }
    auto p = pages.find(id >> 12);
    if (p == pages.end())
      return false;
    auto [a, z] = p->second;
    uint16_t target = id & 4095;
    while (a < z) {
      auto i = a + (z - a) / 2;
      if (blocks[i >> 16]->id[uint16_t(i)] < target)
        a = i + 1;
      else
        z = i;
    }
    if (a == p->second.end)
      return false;
    auto &block = *blocks[a >> 16];
    uint16_t slot = a;
    if (block.id[slot] != target)
      return false;
    pos = {block.lon[slot] / 1e7, block.lat[slot] / 1e7};
    return true;
  }
};
J tags(const osmium::OSMObject &o) {
  J t = J::object();
  for (auto &kv : o.tags())
    t[kv.key()] = kv.value();
  return t;
}
J origin(const osmium::OSMObject &o, int who, J members = J::array()) {
  return J::array(
      {o.version(), who, o.timestamp().valid() ? J(o.timestamp().seconds_since_epoch()) : J(nullptr), std::move(members)});
}
string key(char c, uint64_t n) { return c + std::to_string(n); }
bool candidateKey(const osmium::TagList &tags) {
  static const std::unordered_set<std::string_view> keys{
      "building",
      "tourism",
      "information",
      "healthcare",
      "office",
      "government",
      "station",
      "theatre:genre",
      "theatre:type",
      "commercial",
      "water",
      "waterway",
      "natural",
      "wetland",
      "place",
      "power",
      "telecom",
      "aerialway",
      "man_made",
      "emergency",
      "boat",
      "motorboat",
      "canoe",
      "leisure",
      "route",
      "ferry",
      "shop",
      "industrial",
      "amenity",
      "landuse",
      "harbour",
      "harbor",
      "port",
      "bridge",
      "bridge:movable",
      "boundary",
      "historic",
      "cave",
      "grotto",
      "cave:entrance",
      "aeroway",
      "castle_type",
      "fortification_type",
      "maritime",
      "military",
      "hazard",
      "communication",
      "club",
      "embankment",
      "wall",
      "marine",
      "sport",
      "lock",
      "mooring",
      "berth",
      "anchorage",
      "no_anchoring",
      "anchoring:conditional",
      "anchorage:conditional",
      "mooring:conditional",
      "seabed",
      "bottom",
      "seabed:surface",
      "ele",
      "landform",
      "mooring_area",
      "mooring_field",
      "protection_title",
      "protected_area",
      "beach",
      "anchoring",
      "motorboat:conditional",
      "boat:conditional",
      "fishing:conditional",
      "maxspeed:boat",
      "maxheight:marine",
      "maxheight:boat",
      "fishing",
      "entry",
      "protect_class",
      "maxdraught",
      "maxdraft",
      "diving",
      "seamark",
      "navigable",
      "tidal",
      "submarine",
      "shipyard",
      "harbourmaster",
      "vhf",
      "fuel:marine",
      "seaway",
      "wreck",
      "generator:source",
      "wildlife",
      "aquaculture",
      "waterway:sign",
      "waterway:buoy",
      "waterway:boat",
      "whitewater",
      "ford",
      "buoy",
      "navigationaid",
      "rapids",
      "craft",
      "webcam",
      "contact:webcam",
      "portage",
      "ice_road",
      "winter_road"};
  for (auto &t : tags) {
    std::string_view k = t.key();
    if (keys.contains(k) || k.starts_with("seamark:") ||
        k.starts_with("whitewater:") || k.starts_with("boat:") ||
        k.starts_with("marine:") || k.starts_with("mooring:") ||
        k.starts_with("vhf:") || k.starts_with("harbour:") ||
        k.starts_with("waterway:"))
      return true;
    if ((k == "railway" || k == "public_transport" || k == "barrier") &&
        protectedUse(t.key(), t.value()))
      return true;
    if (k == "tunnel" || k == "barrier" || k == "railway") {
      string v = t.value();
      if ((k == "tunnel" && v == "yes") ||
          (k == "barrier" && one(v, {"sea_wall", "seawall", "border_control",
                                     "floating_boom"})) ||
          (k == "railway" &&
           one(v, {"rail", "light_rail", "narrow_gauge", "preserved",
                   "funicular", "monorail", "tram", "subway"})))
        return true;
    }
    if (k == "highway" &&
        (std::string_view(t.value()) == "ford" || roadClass(t.value())))
      return true;
  }
  return false;
}
// Keep separately mapped facilities through routing. Only objects with
// chart roles are emitted by the translator.
bool routeCandidate(const J &tags) {
  return !classify(tags).empty() || protectedBuilding(tags);
}
struct Rel {
  J tags, origin;
  bool emit = false;
};
struct Relations {
  std::unordered_map<uint64_t, Rel> relations;
  std::unordered_map<uint64_t, Geo> ways;
  std::unordered_set<uint64_t> visited, needed;
  // Ways carrying their own maritime limit.
  std::unordered_set<uint64_t> limits;
  void mark(uint64_t id) {
    if (!visited.insert(id).second)
      return;
    if (auto i = relations.find(id); i != relations.end())
      for (auto &item : i->second.origin[3]) {
        const auto &ref = item[0].get_ref<const string &>();
        if (ref.front() == 'w')
          needed.insert(std::stoull(ref.substr(1)));
        if (ref.front() == 'r')
          mark(std::stoull(ref.substr(1)));
      }
  }
  // The lines of a limit that no member way already supplies. Regional
  // extracts rarely hold a whole zone, and its enclosed area is not a surface.
  Geo limit(uint64_t id) {
    vector<Geo> lines;
    for (auto &m : relations.at(id).origin[3]) {
      auto &ref = m[0].get_ref<const string &>();
      if (ref[0] != 'w')
        continue;
      auto n = std::stoull(ref.substr(1));
      if (auto it = ways.find(n); it != ways.end() && !limits.contains(n))
        lines.push_back(clone(it->second.get()));
    }
    return collect(std::move(lines), GEOS_MULTILINESTRING);
  }
  Geo assemble(uint64_t id, set<uint64_t> stack = {}) {
    if (stack.size() >= 16 || !stack.insert(id).second)
      throw std::invalid_argument("relation-cycle-or-depth");
    if (!relations.contains(id))
      throw std::invalid_argument("missing-reference");
    auto &r = relations.at(id);
    bool areaRelation = one(str(r.tags, "type"), {"multipolygon", "boundary"});
    vector<Geo> parts;
    vector<Geo> lines[2];
    vector<pair<Geo, bool>> rings;
    for (auto &m : r.origin[3]) {
      auto ref = m[0].get<string>(), role = m[1].get<string>();
      if (ref[0] == 'n' ||
          (areaRelation && !one(role, {"", "outer", "inner"})) ||
          one(role, {"stop", "platform"}))
        continue;
      uint64_t n = std::stoull(ref.substr(1));
      Geo g;
      if (ref[0] == 'r')
        g = assemble(n, stack);
      else if (ways.contains(n))
        g = clone(ways.at(n).get());
      else
        throw std::invalid_argument("missing-reference");
      if (!areaRelation) {
        parts.push_back(std::move(g));
        continue;
      }
      bool hole = role == "inner";
      each(g.get(), [&](Raw p) {
        if (dim(p) == 1)
          lines[hole].push_back(clone(p));
        else if (dim(p) == 2) {
          auto add = [&](Raw ring, bool inner) {
            rings.emplace_back(take(GEOSGeom_createPolygon_r(
                                   ctx(), clone(ring).release(), nullptr, 0)),
                               inner);
          };
          add(GEOSGetExteriorRing_r(ctx(), p), hole);
          for (int i = 0; i < GEOSGetNumInteriorRings_r(ctx(), p); i++)
            add(GEOSGetInteriorRingN_r(ctx(), p, i), !hole);
        } else
          throw std::invalid_argument("invalid-ring-member");
      });
    }
    if (!areaRelation) {
      if (parts.empty())
        throw std::invalid_argument("missing-route-geometry");
      return dissolve(std::move(parts));
    }
    for (bool hole : {false, true}) {
      if (lines[hole].empty())
        continue;
      auto input = collect(std::move(lines[hole]), GEOS_MULTILINESTRING);
      GEOSGeometry *cuts = nullptr, *dangles = nullptr, *bad = nullptr;
      auto polys = take(
          GEOSPolygonize_full_r(ctx(), input.get(), &cuts, &dangles, &bad));
      Geo a(cuts), b(dangles), c(bad);
      if (!empty(cuts) || !empty(dangles) || !empty(bad)) {
        auto ends = boundary(input.get());
        if (!empty(ends.get()))
          throw std::invalid_argument("incomplete-ring");
        auto noded = take(GEOSNode_r(ctx(), input.get()));
        polys = take(
            GEOSPolygonize_full_r(ctx(), noded.get(), &cuts, &dangles, &bad));
        a.reset(cuts);
        b.reset(dangles);
        c.reset(bad);
        if (!empty(cuts) || !empty(dangles) || !empty(bad))
          throw std::invalid_argument("incomplete-ring");
      }
      each(polys.get(), [&](Raw p) {
        auto ring = clone(GEOSGetExteriorRing_r(ctx(), p));
        rings.emplace_back(
            take(GEOSGeom_createPolygon_r(ctx(), ring.release(), nullptr, 0)),
            hole);
      });
    }
    if (rings.empty())
      throw std::invalid_argument("empty-ring");
    // Assign every ring to its smallest strictly larger parent. Alternating
    // outer/inner roles retain islands in lagoons and lakes on islands.
    struct TreeFree {
      void operator()(GEOSSTRtree *t) const { GEOSSTRtree_destroy_r(ctx(), t); }
    };
    std::unique_ptr<GEOSSTRtree, TreeFree> tree(
        GEOSSTRtree_create_r(ctx(), 10));
    vector<double> sizes;
    vector<size_t> ids(rings.size());
    for (size_t i = 0; i < rings.size(); i++) {
      auto g = rings[i].first.get();
      if (!valid(g))
        throw std::invalid_argument("invalid-ring");
      ids[i] = i;
      sizes.push_back(area(g));
      GEOSSTRtree_insert_r(ctx(), tree.get(), g, &ids[i]);
    }
    vector<vector<Geo>> holes(rings.size());
    struct PreparedFree {
      void operator()(const GEOSPreparedGeometry *p) const {
        GEOSPreparedGeom_destroy_r(ctx(), p);
      }
    };
    vector<std::unique_ptr<const GEOSPreparedGeometry, PreparedFree>> parents(
        rings.size());
    auto covers = [&](size_t i, Raw g) {
      if (!parents[i])
        parents[i].reset(GEOSPrepare_r(ctx(), rings[i].first.get()));
      return GEOSPreparedCovers_r(ctx(), parents[i].get(), g) == 1;
    };
    for (size_t j = 0; j < rings.size(); j++) {
      auto [g, inner] = pair{rings[j].first.get(), rings[j].second};
      vector<size_t> near;
      GEOSSTRtree_query_r(
          ctx(), tree.get(), g,
          [](void *p, void *v) {
            static_cast<vector<size_t> *>(v)->push_back(
                *static_cast<size_t *>(p));
          },
          &near);
      size_t parent = rings.size();
      for (auto i : near)
        if (sizes[i] > sizes[j] &&
            (parent == rings.size() || sizes[i] < sizes[parent]) &&
            covers(i, g))
          parent = i;
      if (parent == rings.size()) {
        if (inner)
          throw std::invalid_argument("uncontained-ring");
        continue;
      }
      if (rings[parent].second == inner)
        throw std::invalid_argument("inconsistent-ring-roles");
      if (inner)
        holes[parent].push_back(clone(GEOSGetExteriorRing_r(ctx(), g)));
    }
    for (size_t i = 0; i < rings.size(); i++)
      if (!rings[i].second) {
        vector<GEOSGeometry *> raw;
        for (auto &h : holes[i])
          raw.push_back(h.release());
        auto exterior =
            clone(GEOSGetExteriorRing_r(ctx(), rings[i].first.get()));
        parts.push_back(take(GEOSGeom_createPolygon_r(ctx(), exterior.release(),
                                                      raw.data(), raw.size())));
      }
    auto g = collect(std::move(parts), GEOS_MULTIPOLYGON);
    if (!valid(g.get())) {
      // Complete, individually valid OSM rings may share nodes/segments.
      // Merge shells and subtract holes by role, never fill missing members.
      auto options = GEOSMakeValidParams_create_r(ctx());
      GEOSMakeValidParams_setMethod_r(ctx(), options,
                                      GEOS_MAKE_VALID_STRUCTURE);
      GEOSMakeValidParams_setKeepCollapsed_r(ctx(), options, 0);
      Geo fixed(GEOSMakeValidWithParams_r(ctx(), g.get(), options));
      GEOSMakeValidParams_destroy_r(ctx(), options);
      if (!fixed || dim(fixed.get()) != 2 || !valid(fixed.get()) ||
          std::abs(area(g.get()) - area(fixed.get())) >
              std::max(1e-10, area(g.get()) * .0001))
        throw std::invalid_argument("invalid-relation");
      g = std::move(fixed);
    }
    if (empty(g.get()))
      throw std::invalid_argument("invalid-relation");
    return g;
  }
};
uint64_t revision(char c, uint64_t id, uint32_t version) {
  check(id > 0 && id < (1ULL << 40) && version < (1 << 22),
        "revision out of range");
  return (uint64_t(c == 'r' ? 2 : c == 'w') << 62) | (id << 22) | version;
}
struct Bins {
  File out;
  string source;
  map<Cell, Bytes> buffers;
  File path(Cell k) const {
    return out / (source + "." + std::to_string(k[0]) + "." +
                  std::to_string(k[1]) + ".route.zst");
  }
  void flush(Cell c, Bytes &data) {
    if (data.empty())
      return;
    auto block = compress(data, 2);
    std::ofstream f(path(c), std::ios::binary | std::ios::app);
    f.write((char *)block.data(), block.size());
    f.close();
    check(bool(f), "write routed objects");
    data.clear();
    if (data.capacity() > 512 * 1024)
      Bytes{}.swap(data);
  }
};
} // namespace

J ingest(const vector<File> &paths, int source, int primary, const Sink &sink,
         bool sorted, const vector<Box> &windows, std::ostream *journal) {
  Locations locations(sorted);
  Relations rel;
  J result = {{"counts", J::object()}, {"rejected", J::object()}};
  auto &counts = result["counts"];
  auto &rejected = result["rejected"];
  using namespace osmium::osm_entity_bits;
  auto read = [&](auto entities, const auto &fn) {
    for (int index = 0; index < int(paths.size()); index++) {
      auto path = paths[index];
      osmium::io::File file(path.string());
      osmium::io::Reader reader(file, entities);
      auto date = reader.header().get("osmosis_replication_timestamp");
      if (!date.empty())
        result["date"] = date;
      while (auto buffer = reader.read())
        for (auto &obj : buffer.select<osmium::OSMObject>())
          fn(obj, index);
      reader.close();
    }
  };
  // Index padded windows once. Avoid a linear scan per tagged node and way.
  std::unordered_map<int, vector<Box>> bins;
  auto visit = [&](const Box &b, auto test) {
    for (int x = int(floor(4 * b[0])); x <= int(floor(4 * b[2])); x++)
      for (int y = int(floor(4 * b[1])); y <= int(floor(4 * b[3])); y++)
        if (test(x * 1024 + y))
          return true;
    return false;
  };
  for (auto &b : windows)
    visit(b, [&](int i) {
      bins[i].push_back(b);
      return false;
    });
  auto wanted = [&](Box b) {
    return visit(b, [&](int i) {
      auto it = bins.find(i);
      return it != bins.end() && std::ranges::any_of(it->second, [&](auto &a) {
               return touches(a, b);
             });
    });
  };
  std::unordered_set<uint64_t> seeds, primaryObjects;
  uint64_t last = 0;
  auto remember = [&](char c, uint64_t id, uint32_t v) {
    if (!journal || v <= 1)
      return;
    auto r = revision(c, id, v);
    check(r > last, "expected sorted Geofabrik revision stream");
    last = r;
    static_assert(std::endian::native == std::endian::little);
    journal->write((char *)&r, sizeof(r));
  };
  vector<pair<uint64_t, unsigned>> versions;
  // Small overlapping windows need a revision election before *any*
  // coordinate, relation member or feature is retained. Do this during
  // the relation scan, leaving sorted regional PBFs on their fast path.
  std::unordered_map<uint64_t, uint32_t> revs;
  read(sorted ? relation : (node | way | relation), [&](auto &obj, int index) {
    if (obj.type() != osmium::item_type::relation) {
      auto id = revision(obj.type() == osmium::item_type::node ? 'n' : 'w',
                         obj.positive_id(), 0);
      if (index < primary)
        primaryObjects.insert(id);
      auto &version = revs[id];
      version = std::max(version, obj.version());
      return;
    }
    auto &r = static_cast<const osmium::Relation &>(obj);
    if (r.version() > 1)
      versions.emplace_back(r.positive_id(), r.version());
    J t = tags(r);
    bool use = routeCandidate(t);
    if (index < primary && use)
      seeds.insert(r.positive_id());
    auto &entry = rel.relations[r.positive_id()];
    if (!entry.origin.is_null() && entry.origin[0] >= r.version())
      return;
    J refs = J::array();
    for (auto &m : r.members())
      refs.push_back(
          J::array({key(osmium::item_type_to_char(m.type()), m.positive_ref()),
                    m.role()}));
    entry = {std::move(t), origin(r, source + index, std::move(refs)), use};
  });
  for (auto id : seeds)
    rel.mark(id);
  counts["relations"] = rel.relations.size();
  std::erase_if(rel.relations,
                [&](auto &r) { return !rel.visited.contains(r.first); });
  rel.visited.clear();
  uint64_t nodes = 0, ways = 0, located = 0, admitted = 0;
  // The cheap gate only avoids building dictionaries for irrelevant tags.
  // Revision tombstones are recorded even when tags or location changed.
  auto keep = [&](const osmium::OSMObject &o, char c) {
    remember(c, o.positive_id(), o.version());
    if (sorted)
      return true;
    auto id = revision(c, o.positive_id(), 0);
    auto it = revs.find(id);
    if (it == revs.end() || it->second != o.version())
      return false;
    revs.erase(it); // first locked input wins an equal revision
    return o.visible();
  };
  auto onNode = [&](auto &o, int index) {
    auto &n = static_cast<const osmium::Node &>(o);
    ++nodes;
    if (!keep(n, 'n') || !n.location().valid())
      return;
    locations.add(n.positive_id(), n.location());
    if (n.tags().empty() || !candidateKey(n.tags()) ||
        (!sorted &&
         !primaryObjects.contains(revision('n', n.positive_id(), 0))))
      return;
    double x = n.location().lon(), y = n.location().lat();
    if (!wanted({x, y, x, y}))
      return;
    J t = tags(n);
    if (!routeCandidate(t))
      return;
    auto g = take(GEOSGeom_createPointFromXY_r(ctx(), x, y));
    ++admitted;
    sink(key('n', n.positive_id()), t, origin(n, source + index), g.get());
  };
  auto onWay = [&](auto &o, int index) {
    auto &w = static_cast<const osmium::Way &>(o);
    ++ways;
    if (!keep(w, 'w'))
      return;
    bool member = rel.needed.contains(w.positive_id());
    bool select =
        !w.tags().empty() && candidateKey(w.tags()) &&
        (sorted || primaryObjects.contains(revision('w', w.positive_id(), 0)));
    if (!member && !select)
      return;
    J t;
    bool building = w.tags().has_key("building");
    bool deferred = building || w.tags().has_key("highway");
    if (select && !deferred) {
      t = tags(w);
      select = routeCandidate(t) || (member && str(t, "waterway") == "stream");
    }
    if (!member && !select)
      return;
    ++located;
    vector<XY> pts;
    pts.reserve(w.nodes().size());
    Box b{180, 90, -180, -90};
    for (auto &nd : w.nodes()) {
      XY xy;
      if (!locations.get(nd.positive_ref(), xy)) {
        add(rejected, "missing-node");
        return;
      }
      if (pts.empty() || pts.back() != xy)
        pts.push_back(xy);
      expand(b, {xy[0], xy[1], xy[0], xy[1]});
    }
    if (pts.size() < 2) {
      add(rejected, "short-way");
      return;
    }
    if (member)
      rel.ways[w.positive_id()] = line(pts);
    if (select && !deferred && !maritimeLimit(t).empty())
      rel.limits.insert(w.positive_id());
    if (!select || !wanted(b))
      return;
    if (deferred) {
      t = tags(w);
      if (!routeCandidate(t) && !(member && str(t, "waterway") == "stream"))
        return;
    }
    bool closed = pts.size() > 3 && w.nodes().is_closed() &&
                  str(t, "area") != "no" && !t.contains("highway") &&
                  !t.contains("route") && !lineOnly(t) &&
                  (str(t, "natural") != "coastline" || island(t));
    auto g = closed ? polygon(pts) : line(pts);
    if (closed && !valid(g.get())) {
      // Retain nautical lines without inferring water or land from damaged
      // rings.
      if (auto roles = classify(t); roles.empty() ||
          (building && roles.front().kind == "Building")) {
        add(rejected, "invalid-area");
        return;
      }
      add(counts, "invalid-area-as-line");
      g = line(pts);
    }
    ++admitted;
    sink(key('w', w.positive_id()), t, origin(w, source + index), g.get());
  };
  if (sorted) {
    bool waysStarted = false;
    read(node | way, [&](auto &o, int i) {
      if (o.type() == osmium::item_type::node) {
        check(!waysStarted, "node after way");
        onNode(o, i);
      } else {
        waysStarted = true;
        onWay(o, i);
      }
    });
  } else {
    read(node, onNode);
    read(way, onWay);
  }
  for (auto [id, v] : versions)
    remember('r', id, v);
  for (auto &[id, r] : rel.relations)
    if (r.emit && seeds.contains(id)) {
      Geo g;
      bool limit = lineOnly(r.tags);
      try {
        g = limit ? rel.limit(id) : rel.assemble(id);
      } catch (const std::invalid_argument &e) {
        add(rejected, e.what());
        if (r.origin[3].size() > 400 || r.tags.contains("seamark:type"))
          std::cerr << "Rejected r" << id << " " << str(r.tags, "name") << " "
                    << e.what() << "\n";
        continue;
      }
      if (empty(g.get())) {
        if (limit)
          add(counts, "limits-on-member-ways");
        else
          add(rejected, "empty-relation");
        continue;
      }
      ++admitted;
      sink(key('r', id), r.tags, r.origin, g.get());
    }
  counts["nodes"] = nodes;
  counts["ways"] = ways;
  counts["locatedWays"] = located;
  counts["classified"] = admitted;
  return result;
}
// Use shared OSM node IDs, not geographic proximity, so a bridge or two
// touching envelopes cannot imply waterway connectivity.
std::set<uint64_t> connectedWaterways(const File &pbf) {
  struct Way {
    uint64_t id;
    size_t parent, size = 1;
    bool seed;
  };
  vector<Way> ways;
  std::unordered_map<uint64_t, size_t> owners;
  auto root = [&](size_t i) {
    while (ways[i].parent != i) {
      ways[i].parent = ways[ways[i].parent].parent;
      i = ways[i].parent;
    }
    return i;
  };
  auto merge = [&](size_t a, size_t b) {
    a = root(a);
    b = root(b);
    if (a == b) return;
    if (ways[a].size < ways[b].size) std::swap(a, b);
    ways[b].parent = a;
    ways[a].size += ways[b].size;
    ways[a].seed |= ways[b].seed;
  };
  osmium::io::Reader reader(pbf.string(), osmium::osm_entity_bits::way);
  while (auto buffer = reader.read()) {
    for (auto &w : buffer.select<osmium::Way>()) {
      const auto *kind = w.tags()["waterway"];
      if (!kind || !one(kind, {"river", "canal", "fairway", "stream"})) continue;
      auto t = tags(w);
      if (!networkCandidate(t)) continue;
      bool seed = discoveryChannel(t, nullptr);
      auto i = ways.size();
      ways.push_back({w.positive_id(), i, 1, seed});
      for (auto &ref : w.nodes()) {
        auto [it, inserted] = owners.try_emplace(ref.positive_ref(), i);
        if (!inserted) merge(i, it->second);
      }
    }
  }
  reader.close();
  std::set<uint64_t> result;
  for (size_t i = 0; i < ways.size(); ++i)
    if (ways[root(i)].seed) result.insert(ways[i].id);
  return result;
}
void route(const J &plan, string source, const File &pbf, const File &out) {
  fs::create_directories(out);
  const auto &order = plan.at("sourceOrder");
  auto it = std::find(order.begin(), order.end(), source);
  check(it != order.end(), "missing source ordinal");
  int who = it - order.begin();
  string url = plan.at("sources").at(source);
  double ctx = plan["policy"]["contextDegrees"];
  Bins bins{out, source, {}};
  vector<Box> windows;
  for (auto &job : plan["jobs"])
    for (auto &c : job["cells"])
      if (std::find(c[1].begin(), c[1].end(), source) != c[1].end()) {
        Cell k = c[0];
        windows.push_back(pad(bounds(k[0], k[1]), ctx, ctx));
        bins.buffers[k];
        fs::remove(bins.path(k));
      }
  check(!windows.empty(), "no assigned cells");
  auto start = Clock::now();
  auto journal = out / (source + ".versions");
  std::ofstream log(journal, std::ios::binary);
  uint64_t routed = 0;
  auto store = [&](const string &id, const J &t, const J &origin, Raw g) {
    auto b = extent(g);
    Bytes bytes;
    const bool large =
        dim(g) == 2 && GEOSGetNumCoordinates_r(chart::ctx(), g) > 20000;
    J full;
    if (large)
      full = J::array({anchor(g), b, area(g)});
    for (int x = int(floor((b[0] - ctx) * 4));
         x <= int(floor((b[2] + ctx) * 4)); x++)
      for (int y = int(floor((b[1] - ctx) * 4));
           y <= int(floor((b[3] + ctx) * 4)); y++) {
        auto it = bins.buffers.find({x, y});
        if (it == bins.buffers.end())
          continue;
        auto box = pad(bounds(x, y), ctx, ctx);
        // Most features, especially buildings, are entirely inside one bin.
        if ((b[0] < box[0] || b[1] < box[1] || b[2] > box[2] ||
             b[3] > box[3]) &&
            dim(g) > 0 && !intersects(g, rect(box).get()))
          continue;
        if (large) {
          // Preserve full context and the global symbol. Temporary clip lines
          // lie outside the padded cell and cannot become chart edges.
          auto box = pad(bounds(x, y), ctx + .005, ctx + .005);
          auto piece = take(GEOSClipByRect_r(chart::ctx(), g, box[0], box[1],
                                             box[2], box[3]));
          if (empty(piece.get()))
            continue;
          if (!valid(piece.get()))
            piece = polygonal(piece.get());
          bytes = J::to_cbor(
              J::array({id, t, origin, J::binary(wkb(piece.get())), full}));
        } else if (bytes.empty())
          bytes = J::to_cbor(J::array({id, t, origin, J::binary(wkb(g))}));
        auto &data = it->second;
        check(bytes.size() < 64u << 20, "routed object too large");
        uint32_t size = bytes.size();
        auto p = (uint8_t *)&size;
        data.insert(data.end(), p, p + 4);
        data.insert(data.end(), bytes.begin(), bytes.end());
        ++routed;
        if (data.size() >= 131072)
          bins.flush(it->first, data);
      }
  };
  auto meta = ingest({pbf}, who, 1, store, true, windows, &log);
  log.close();
  check(bool(log), "revision write error");
  check(meta.contains("date"), "missing PBF replication timestamp");
  meta["counts"]["routed"] = routed;
  for (auto &[k, v] : bins.buffers) {
    bins.flush(k, v);
    auto file = bins.path(k);
    meta["files"][file.filename().string()] =
        fs::exists(file) ? J(digest(file)) : J(nullptr);
  }
  meta["url"] = url;
  meta["bytes"] = fs::file_size(pbf);
  meta["sha256"] = digest(pbf);
  if (plan.contains("supplemental") && source == str(plan.at("supplemental"), "name")) {
    const auto &extra = plan.at("supplemental");
    check(meta.at("sha256") == extra.at("sha256") && meta.at("date") == extra.at("date"),
          "supplementary snapshot differs from discovery manifest");
  }
  meta["revisionSha256"] = digest(journal);
  save(out / (source + ".json"), serial(meta));
  std::cout << source << " " << meta["counts"] << " rejected "
            << meta["rejected"] << " seconds " << seconds(start) << std::endl;
}
Objects load(const File &root, const J &meta, Cell cell, const J &names, J *evidence) {
  Objects rows;
  for (auto &n : names) {
    string name = n;
    auto path = Bins{root, name, {}}.path(cell);
    auto &expected = meta.at(name).at("files").at(path.filename().string());
    if (expected.is_null())
      continue;
    std::ifstream f(path, std::ios::binary);
    Bytes data(fs::file_size(path));
    check(f.read(reinterpret_cast<char *>(data.data()), data.size()) &&
              hash(data) == expected.get<string>(),
          "corrupt routed bin");
    thread_local std::unique_ptr<ZSTD_DCtx, decltype(&ZSTD_freeDCtx)> decoder(
        ZSTD_createDCtx(), ZSTD_freeDCtx);
    Bytes block;
    size_t at = 0;
    while (at < data.size()) {
      size_t size =
          ZSTD_findFrameCompressedSize(data.data() + at, data.size() - at);
      check(!ZSTD_isError(size) && size > 0, "truncated bin");
      auto len = ZSTD_getFrameContentSize(data.data() + at, size);
      check(len <= 65u << 20, "route frame size");
      block.resize(len);
      check(ZSTD_decompressDCtx(decoder.get(), block.data(), len,
                                data.data() + at, size) == len,
            "bad route frame");
      at += size;
      for (size_t p = 0; p < len;) {
        uint32_t count;
        check(len - p >= 4, "short record");
        std::memcpy(&count, block.data() + p, 4);
        p += 4;
        check(count <= len - p, "truncated record");
        auto r = J::from_cbor(block.begin() + p, block.begin() + p + count);
        p += count;
        string k = r[0];
        auto i = rows.find(k);
        if (evidence && i != rows.end() && i->second.origin[0] == r[2][0]) {
          add(*evidence, "equalRevisionCopies");
          if (i->second.tags != r[1] || i->second.origin[3] != r[2][3])
            add(*evidence, "revisionConflicts");
          // Equal revision geometry may differ when an extract clipped a
          // boundary or has stale member coordinates. Report it without
          // silently unioning incompatible shapes or inventing a new version.
          auto geometry = fromWkb(r[3].get_binary());
          auto equal = GEOSEqualsExact_r(ctx(), i->second.geometry.get(), geometry.get(), 1e-7);
          check(equal != 2, "overlap geometry comparison");
          if (!equal) add(*evidence, "geometryConflicts");
        }
        if (i == rows.end() || i->second.origin[0] < r[2][0] ||
            (i->second.origin[0] == r[2][0] && i->second.origin[1] > r[2][1])) {
          auto &o = rows[k];
          o = {k, std::move(r[1]), std::move(r[2]), fromWkb(r[3].get_binary())};
          if (r.size() == 5) {
            o.xy = r[4][0];
            o.box = r[4][1];
            o.fullArea = r[4][2];
          }
        }
      }
    }
  }
  if (names.size() > 1) {
    // Seek the read-only revision index without allocating the whole file per
    // cell.
    for (auto &n : names) {
      auto file = root / (n.get<string>() + ".versions");
      size_t bytes = fs::file_size(file);
      if (!bytes)
        continue;
      check(bytes % 8 == 0, "invalid revision journal");
      int fd = open(file.c_str(), O_RDONLY);
      check(fd >= 0, "revision journal");
      void *buffer = mmap(nullptr, bytes, PROT_READ, MAP_PRIVATE, fd, 0);
      close(fd);
      check(buffer != MAP_FAILED, "revision mapping");
      auto unmap = [bytes](void *p) { munmap(p, bytes); };
      std::unique_ptr<void, decltype(unmap)> owner(buffer, unmap);
      std::span<const uint64_t> journal(static_cast<const uint64_t *>(buffer),
                                        bytes / 8);
      std::erase_if(rows, [&](auto &item) {
        auto &[k, o] = item;
        auto version = revision(k[0], std::stoull(k.substr(1)),
                                o.origin[0].template get<unsigned>());
        auto i = std::upper_bound(journal.begin(), journal.end(), version);
        return i != journal.end() && (*i >> 22) == (version >> 22);
      });
    }
  }
  return rows;
}
void seeds(const vector<string> &paths) {
  set<int64_t> ids;
  size_t n = 0;
  for (size_t i = 1; i < paths.size(); ++i) {
    osmium::io::Reader reader(paths[i], osmium::osm_entity_bits::relation);
    while (auto b = reader.read())
      for (auto &r : b.select<osmium::Relation>()) {
        check(++n <= 100000, "subdivide reference window");
        if (routeCandidate(tags(r)))
          ids.insert(r.id());
      }
    reader.close();
  }
  check(ids.size() <= 50000, "subdivide reference expansion");
  for (auto id : ids)
    std::cout << "r" << id << "\n";
}
} // namespace chart
