// Copyright (c) 2026 Mikhail Grushinskiy
#include <bit>
#include <fstream>
#include <iostream>
#include <map>
#include <osea/reader.hpp>
#include <osea/vocabulary.hpp>
#include <zstd.h>

using namespace osea;
using namespace osea::vocabulary;
// Pin all original assignments. New entries can only follow the frozen prefix.
consteval uint64_t frozen(const auto &entries, size_t n) {
  uint64_t hash = 14695981039346656037ULL;
  const auto add = [&](uint64_t x) { hash = (hash ^ x) * 1099511628211ULL; };
  for (size_t i = 0; i < n; ++i) {
    add(uint16_t(entries[i].id));
    for (uint8_t ch : entries[i].spelling)
      add(ch);
    add(0);
  }
  return hash;
}
static_assert(frozen(classNames, 183) == 0x38267824311a23f4ULL);
static_assert(frozen(attributeNames, 145) == 0xbadc4d2a96e70632ULL);
static_assert(frozen(associationNames, 4) == 0x7c84961f045e7d68ULL);
static_assert(frozen(sourceNames, 584) == 0xdf96e5d305460beaULL);
static_assert(layerNames.size() == 16 && layerOf(Class::KWreck) == Layer::KHazards &&
              layerOf(Class::KOsea_NoticeMark) == Layer::KRules);

static_assert(uint8_t(Producer::OpenStreetMap) == 1);
static_assert(uint8_t(Product::EuropeanCharts) == 1);
static_assert(productName == "osea-v7");
static_assert(producerName == "© OpenStreetMap contributors");
static_assert(spelling(Attribute::KScaleMinimum) == "scaleMinimum");
static_assert(spelling(Source::KName) == "name");
void check(bool ok, int line = __builtin_LINE()) {
  if (!ok)
    throw std::runtime_error("unexpected v7 result at line " + std::to_string(line));
}
template <class F> void reject(F f, int line = __builtin_LINE()) {
  try {
    f();
  } catch (const std::exception &) {
    return;
  }
  throw std::runtime_error("accepted invalid v7 data at line " + std::to_string(line));
}
// Lay out frames by hand, independent of the producer's encoder. The numbers
// are the column IDs of docs/format.md.
enum : unsigned {
  Strings = 1, Identities, Numbers, Classes, Flags, Anchors, AttributeCounts, AttributeKeys,
  AttributeValues, TagCounts, TagKeys, TagValues, Links, PathHeads, Runs, DeltaX, DeltaY,
  DeltaBits, KeepMask, Times
};
std::string var(uint64_t n) {
  std::string s;
  for (; n >= 128; n >>= 7) s += char(n | 128);
  return s + char(n);
}
uint64_t zig(int64_t n) { return n < 0 ? uint64_t(-(n + 1)) * 2 + 1 : uint64_t(n) * 2; }
struct Frame {
  std::map<unsigned, std::string> column;
  std::map<unsigned, std::string> extra; // complete tags of columns to come
  Frame &put(unsigned id, std::initializer_list<uint64_t> values) {
    for (auto n : values) column[id] += var(n);
    return *this;
  }
  Frame &set(unsigned id, std::initializer_list<uint64_t> values) {
    column[id].clear();
    return put(id, values);
  }
  Frame &strings(std::initializer_list<std::string_view> values) {
    for (auto s : values) (column[Strings] += var(s.size())) += s;
    return *this;
  }
  // Small steps are one byte each. Larger ones spill into the bit column.
  Frame &step(int64_t x, int64_t y) {
    for (auto [id, n] : {std::pair{DeltaX, zig(x)}, {DeltaY, zig(y)}}) {
      check(n < 16);
      column[id] += char(n);
    }
    return *this;
  }
  std::string bytes() const {
    std::string s;
    auto add = [&](unsigned tag, const std::string &body) { ((s += var(tag)) += var(body.size())) += body; };
    for (auto &[id, body] : column)
      if (!body.empty()) add(id << 1 | 1, body);
    for (auto &[tag, body] : extra) add(tag, body);
    return s;
  }
};
std::string compress(const std::string &bytes) {
  std::string z(ZSTD_compressBound(bytes.size()), 0);
  const auto context = ZSTD_createCCtx();
  ZSTD_CCtx_setParameter(context, ZSTD_c_checksumFlag, 1);
  const auto n = ZSTD_compress2(context, z.data(), z.size(), bytes.data(), bytes.size());
  ZSTD_freeCCtx(context);
  check(!ZSTD_isError(n));
  z.resize(n);
  return z;
}
constexpr uint64_t code(auto id) { return uint16_t(id); }
// One land surface and one building with every kind of value.
Frame surfaceFrame() {
  Frame f;
  f.strings({"b5_0_0"});
  f.put(Identities, {0 << 2 | 3}).put(Classes, {code(Class::KLandArea)}).put(Flags, {0});
  f.put(AttributeCounts, {0}).put(TagCounts, {0}).put(Links, {0});
  f.put(PathHeads, {1, 1 << 3, 0}).step(1, 1);
  return f;
}
Frame thematicFrame() {
  Frame f;
  f.strings({"Custom:名", "Ångström / العربية", "/Light", "other"});
  f.put(Identities, {0}).put(Numbers, {zig(1)}).put(Classes, {code(Class::KBuilding)});
  f.put(AttributeCounts, {3}).put(AttributeKeys, {code(Attribute::KFeatureName), 0, 0, code(Attribute::KElevation)});
  // null, [false, 5.25, -7], -1.5
  f.put(AttributeValues, {2 << 3 | 5, 3 << 3 | 3, 0 << 3 | 5, 2 << 3 | 7, zig(525), 6 << 3 | 1, 1 << 3 | 7, zig(-15)});
  f.put(TagCounts, {2}).put(TagKeys, {code(Source::KName), 0, 3}).put(TagValues, {1 << 1 | 1, 1 << 1 | 1});
  f.put(Links, {1, code(vocabulary::Association::KOsea_coLocated), 0, 4 << 2 | 0, zig(0)});
  f.put(PathHeads, {1, 1 << 3, 0}).step(2, 3).put(Flags, {2 << 1 | 1}).put(Anchors, {zig(1), zig(0)});
  return f;
}
Frame inspectionFrame(bool thematic) {
  Frame f;
  if (!thematic) return f.put(TagCounts, {0}).put(Times, {0});
  return f.put(TagCounts, {1}).put(TagKeys, {code(Source::KHighway)})
          .put(TagValues, {uint64_t(valueCode("highway", "motorway")) << 1})
          .put(Times, {1 + zig(1700000000)});
}
struct Slice {
  Frame surface = surfaceFrame(), rows = thematicFrame();
  Frame detail = inspectionFrame(true);
  unsigned version = 7, views = detailViews, layers = layerBit(Layer::KLand) | 1u << 30, count = 1;
  std::string directoryTail;
  void write(const Tile &t) const {
    const std::array raw{surface.bytes(), rows.bytes()};
    const std::array info{inspectionFrame(false).bytes(), detail.bytes()};
    std::array<std::string, 2> core, extra;
    for (int i : {0, 1}) core[i] = compress(raw[i]), extra[i] = compress(info[i]);
    std::string table = var(1) + var(count) + var(0) + var(10000) + var(0) + var(0) +
                        var(layerBit(Layer::KNames)) + var(layers);
    for (int side = 0; side < 4; ++side) table += var(0) + var(0);
    for (auto part : std::initializer_list<const std::array<std::string, 2> *>{&core, &raw, &extra, &info})
      for (int i : {0, 1}) table += var((*part)[i].size());
    table += directoryTail;
    const auto packed = compress(table);
    std::ofstream file(t.file, std::ios::binary);
    auto put = [&](uint32_t n, unsigned bytes = 4) {
      while (bytes--) {
        file.put(char(n));
        n >>= 8;
      }
    };
    file.write("OSEA", 4);
    put(version, 2);
    put(views, 2);
    for (int n : {0, 0, 2500000, 2500000}) put(n);
    put(2);
    put(packed.size());
    put(table.size());
    file << packed << core[0] << extra[0] << core[1] << extra[1];
    check(file.good());
  }
};
int main(int argc, char **argv) try {
  check(argc == 2);
  check(packSquare({151, -34, 151.25, -33.75}) == "s45-e150");
  check(packSquare({139.75, 35.5, 140, 35.75}) == "n30-e135");
  check(packSquare({2.25, 48.75, 2.5, 49}) == "n45-e0");
  static_assert(blockViews(detailViews, 15000) == bandBit(5) &&
                blockViews(detailViews, 65000) == bandBit(5) &&
                blockViews(detailViews, 65001) == detailViews);
  static_assert(viewScale(4, 700000, 90000) == 700000 &&
                viewScale(5, 700000, 90000) == 90000 &&
                viewScale(5, 700000, 65000) == 65000 &&
                viewScale(4, 700000, 200000) == 200000);
  static_assert(bandForScale(0) == 5 && bandForScale(15000) == 5 && !bandBit(6));
  reject([] { tileIdentity("b6_0_0.osea"); });
  auto t = tileIdentity("b5_0_0.osea");
  t.file = std::filesystem::path(argv[1]) / t.id;
  auto verifyTile = [&] { verify(t); };
  auto accepts = [&](const Slice &s, int line = __builtin_LINE()) {
    s.write(t);
    try {
      verify(t);
    } catch (const std::exception &e) {
      throw std::runtime_error(std::string(e.what()) + " at line " + std::to_string(line));
    }
  };
  auto rejects = [&](const Slice &s, int line = __builtin_LINE()) {
    s.write(t);
    reject(verifyTile, line);
  };
  const Slice plain;
  accepts(plain);
  Query q;
  q.surfaces = false;
  auto stats = read(t, q, [](Feature &&f) {
    check(f.id == "n1/Building" && f.classCode == Class::KBuilding &&
          f.associations.at(0).code == vocabulary::Association::KOsea_coLocated);
    check(f.type == "Building" && f.attributes.at("scaleMinimum") == 10000);
    check(f.attributes.at("featureName").is_null() &&
          !f.attributes.contains("absent") && f.attributes.at("elevation") == -1.5);
    check(f.attributes.at("Custom:名") == Json::array({false, 5.25, -7}));
    check(f.source.at("name") == "Ångström / العربية" && f.source.at("other") == "Ångström / العربية");
    check(f.associations.at(0).type == "osea:coLocated" && f.associations.at(0).target == "n1/Light");
    check(f.geometry.at(0).points.at(0) == Point{20, 30} && *f.anchor == Point{30, 30} && f.ownsSymbol);
    check(f.provenance == 1700000000 && f.source.at("highway") == "motorway");
  });
  check(stats.blocks == 1 && stats.features == 1 && !stats.unknown);
  Query core = q;
  core.inspection = false;
  auto fast = read(t, core, [](Feature &&f) {
    check(f.provenance.is_null() && !f.source.contains("highway") &&
          f.source.at("name") == "Ångström / العربية");
  });
  check(fast.features == 1 && fast.decoded < stats.decoded &&
        fast.compressed < stats.compressed);
  // A client that shows no buildings does not even open their block.
  Query layered = core;
  layered.layers = layerBit(Layer::KAids);
  check(read(t, layered, [](Feature &&) {}).blocks == 0);
  // Without any layer not even the shared surface is needed.
  layered.layers = 0;
  check(read(t, layered, [](Feature &&) {}).blocks == 0);
  layered.layers = layerBit(Layer::KAids) | layerBit(Layer::KLand);
  check(read(t, layered, [](Feature &&) {}).features == 1);
  // The tile lies on the far side of a query that crosses the antimeridian.
  Query crossing = core;
  crossing.bounds = {170, -10, -170, 10};
  check(read(t, crossing, [](Feature &&) {}).features == 0);
  crossing.bounds = {170, -10, 0, 10};
  check(read(t, crossing, [](Feature &&) {}).features == 1);

  // Read what a later producer adds. Nothing on the chart may go missing.
  {
    auto newer = plain;
    newer.rows.extra[100 << 1] = "ignored";
    accepts(newer);
    newer.rows.extra = {{100 << 1 | 1, "essential"}};
    rejects(newer);
    newer = plain;
    newer.rows.set(Classes, {2000}).set(TagKeys, {code(Source::KName), 2001}).put(AttributeKeys, {});
    newer.rows.set(AttributeKeys, {code(Attribute::KFeatureName), 2002, 2003});
    newer.detail.set(TagValues, {4000 << 1});
    accepts(newer);
    auto seen = read(t, q, [](Feature &&f) {
      check(f.type == "osea:Unknown-2000" && f.id == "n1/osea:Unknown-2000" &&
            f.classCode == Class::Literal && f.attributes.size() == 2 && f.source.size() == 1);
    });
    check(seen.features == 1 && seen.unknown == 5);
    // Without a name for the class, its block is the only guide to its layer.
    layered.layers = 1u << 30;
    check(read(t, layered, [](Feature &&) {}).features == 1);
  }
  {
    // A block has to say what it holds, and OSM numbers stay in range.
    auto broken = plain;
    broken.layers = 0;
    rejects(broken);
    const uint64_t far = zig(INT64_MAX / 2);
    broken = plain;
    broken.rows.set(Numbers, {far});
    broken.rows.set(Links, {1, code(vocabulary::Association::KOsea_coLocated), 0, 4 << 2 | 0, far});
    accepts(broken);
    broken.rows.set(Links, {1, code(vocabulary::Association::KOsea_coLocated), 0, 4 << 2 | 0, zig(1)});
    accepts(broken);
    broken.rows.set(Numbers, {zig(-1)});
    rejects(broken);
    broken.rows.set(Numbers, {zig(5)});
    broken.rows.set(Links, {1, code(vocabulary::Association::KOsea_coLocated), 0, 4 << 2 | 0, zig(-6)});
    rejects(broken);
  }
  plain.write(t);
  {
    std::fstream bad(t.file, std::ios::binary | std::ios::out | std::ios::in);
    bad.seekp(-5, std::ios::end);
    bad.put(char(0xff));
  }
  reject(verifyTile);
  check(read(t, core, [](Feature &&) {}).features == 1);
  // A standalone Approach file shares Harbor's payload. A normal read
  // skips the Harbor-only block, but verification must check both streams.
  {
    auto approach = tileIdentity("b4_0_0.osea");
    approach.file = t.file;
    approach.featureCount = 0;
    plain.write(t);
    verify(approach);
    auto surface = read(approach, {}, [](Feature &&) {});
    check(surface.blocks == 1);
    Limits budget;
    budget.totalBytes = surface.decoded;
    reject([&] { verify(approach, budget); });
    auto damaged = plain;
    damaged.rows.extra[100 << 1 | 1] = "";
    damaged.write(t);
    check(read(approach, {}, [](Feature &&) {}).blocks == 1);
    reject([&] { verify(approach); });
    auto harbor = tileIdentity("b5_0_0.osea");
    harbor.file = t.file;
    harbor.featureCount = 1;
    auto masked = plain;
    masked.surface.put(KeepMask, {1});
    masked.write(t);
    verify(approach);
    verify(harbor);
    check(read(approach, {}, [](Feature &&f) {
      check(f.geometry.front().points == std::vector<Point>{{10, 10}});
    }).features == 1);
    masked.surface.column[KeepMask] = std::string(1, 0);
    masked.write(t);
    reject([&] { verify(approach); });
    reject([&] { verify(harbor); });
    // Clear the second vertex. Its negative longitude is outside this tile
    // even though the remaining four vertices form an in-bounds triangle.
    masked = plain;
    masked.surface.set(PathHeads, {1, 4 << 3 | 2, 0});
    for (auto id : {DeltaX, DeltaY}) masked.surface.column[id].clear();
    masked.surface.step(1, 1).step(-3, 0).step(6, 2).step(-1, 3).put(Runs, {0}).put(KeepMask, {0b11101});
    masked.write(t);
    reject([&] { verify(approach); });
    reject([&] { verify(harbor); });
  }
  for (auto heads : {std::initializer_list<uint64_t>{1, 1 << 3 | 1, 0}, {1, 2 << 3, 0}, {1, 1 << 3}, {1, 1 << 3, 0, 0},
                     {1, 3 << 3 | 3, 0}}) {
    auto bad = plain;
    bad.rows.set(PathHeads, heads);
    rejects(bad);
  }
  // Names can always be spelled out. A known spelling still gets its code.
  auto escaped = plain;
  escaped.rows.strings({"Building", "osea:coLocated"});
  escaped.rows.set(Classes, {0, 4}).set(Links, {1, 0, 5, 0, 4 << 2, 0});
  accepts(escaped);
  read(t, q, [](Feature &&f) {
    check(f.classCode == Class::KBuilding &&
          f.associations.at(0).code == vocabulary::Association::KOsea_coLocated);
  });
  escaped.rows.set(Classes, {0, 0}).set(Links, {1, 0, 0, 1});
  accepts(escaped);
  read(t, q, [](Feature &&f) {
    check(f.classCode == Class::Literal && f.type == "Custom:名" &&
          f.associations.at(0).code == vocabulary::Association::Literal &&
          f.associations.at(0).type == "Custom:名" && f.associations.at(0).target == f.id);
  });
  // Long steps, an exact path and a run that reads backwards.
  auto wide = plain;
  wide.rows.set(PathHeads, {2, 3 << 3 | 4 | 1, 2 << 3 | 1, 0});
  for (auto id : {DeltaX, DeltaY}) wide.rows.column[id].clear();
  // zigzag 200 = 1100 1000b: exponent code 9<<3 without its leading bits, five low bits.
  wide.rows.step(7, 7).step(1, 1);
  wide.rows.column[DeltaX] += char(5 << 3 | (200 >> 4 & 7));
  wide.rows.column[DeltaY] += char(0);
  wide.rows.column[DeltaBits] = std::string(1, char(200 & 15));
  wide.rows.put(Runs, {0, 2, 2 << 2 | 1, zig(2)}).set(Flags, {1 << 1 | 1}).column.erase(Anchors);
  accepts(wide);
  read(t, core, [](Feature &&f) {
    check(f.geometry.at(0).points == std::vector<Point>{{7, 7}, {8, 8}, {108, 8}});
    check(f.geometry.at(1).points == std::vector<Point>{{108, 8}, {8, 8}} && *f.anchor == Point{7, 7});
  });
  auto broken = wide;
  broken.rows.column[DeltaBits] += '\0';
  rejects(broken);
  broken = wide;
  broken.rows.column[DeltaBits] = std::string(1, char(0x80 | (200 & 15)));
  rejects(broken);
  broken = wide;
  broken.rows.set(Runs, {0, 2, 2 << 2 | 1, zig(3)});
  rejects(broken);
  plain.write(t);
  Limits limits;
  limits.totalBytes = stats.decoded - 1;
  reject([&] { read(t, q, [](Feature &&) {}, limits); });
  limits = {};
  limits.metadataBytes = 32;
  reject([&] { verify(t, limits); });
  std::stop_source stop;
  stop.request_stop();
  reject([&] { verify(t, {}, stop.get_token()); });
  std::filesystem::resize_file(t.file, std::filesystem::file_size(t.file) - 1);
  reject(verifyTile);
  // Rows may follow the surface shoreline, but only when the header says so.
  auto shared = plain;
  shared.views |= 256;
  shared.surface.set(PathHeads, {1, 3 << 3 | 1, 0}).put(Runs, {0}).step(1, 1).step(1, 1);
  shared.rows.set(PathHeads, {1, 3 << 3 | 1, 0}).put(Runs, {3, 3 << 2 | 3, zig(2)}).set(Flags, {1}).column.erase(Anchors);
  for (auto id : {DeltaX, DeltaY}) shared.rows.column.erase(id);
  accepts(shared);
  auto selected = read(t, core, [](Feature &&f) {
    check(f.geometry.at(0).points ==
          std::vector<Point>{{30, 30}, {20, 20}, {10, 10}});
  });
  check(selected.blocks == 2 && selected.features == 1);
  shared.views &= ~256u;
  rejects(shared);
  shared.views |= 256;
  shared.rows.set(Runs, {3, 3 << 2 | 3, zig(1)});
  rejects(shared);
  for (auto change : std::initializer_list<void (*)(Slice &)>{
           [](Slice &s) { s.version = 6; },
           [](Slice &s) { s.directoryTail = std::string(1, 0); },
           [](Slice &s) { s.layers = layerBit(Layer::KAids); },
           [](Slice &s) { s.count = 65; },
           [](Slice &s) { s.count = 2; },
           [](Slice &s) { s.rows.set(Classes, {0, 99}); },
           [](Slice &s) { s.rows.set(Flags, {7}); },
           [](Slice &s) { s.rows.set(TagCounts, {3}); },
           [](Slice &s) { s.rows.set(TagKeys, {code(Source::KName), code(Source::KName)}); },
           [](Slice &s) { s.rows.set(TagValues, {1 << 1 | 1, 9 << 1 | 1}); },
           [](Slice &s) { s.rows.set(Links, {1, 1, 2}); },
           [](Slice &s) { s.rows.set(Numbers, {zig(-1)}); },
           [](Slice &s) { s.rows.set(AttributeValues, {2 << 3 | 5, 1 << 3 | 6, 0, 0}); },
           [](Slice &s) { s.rows.put(AttributeValues, {0}); },
           [](Slice &s) { s.rows.set(AttributeKeys, {2, 2, 2}); },
           [](Slice &s) { s.rows.set(AttributeKeys, {code(Attribute::KScaleMinimum), 2003, 2004}); },
           [](Slice &s) { s.detail.set(Times, {1 + zig(-5)}); },
           [](Slice &s) { s.rows.column[Classes] = "\x80"; },
           [](Slice &s) { s.rows.column[Classes] = std::string("\x81\0", 2); }}) {
    auto bad = plain;
    change(bad);
    rejects(bad);
  }
  plain.write(t);
  q.features = false;
  q.surfaces = true;
  check(read(t, q, [](Feature &&) {}).blocks == 1);
  std::filesystem::remove(t.file);
  return 0;
} catch (const std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
