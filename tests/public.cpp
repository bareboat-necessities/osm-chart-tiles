#include <fstream>
#include <iostream>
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
static_assert(frozen(classNames, 154) == 0xa075f245c94dcfc3ULL);
static_assert(frozen(attributeNames, 76) == 0xfff7a643be2db48aULL);
static_assert(frozen(associationNames, 3) == 0xa740b64fd3774120ULL);
static_assert(frozen(sourceNames, 88) == 0x3e5d3f73b3ecd7a8ULL);

static_assert(uint8_t(Producer::OpenStreetMap) == 1);
static_assert(uint8_t(Product::EuropeanCharts) == 1);
static_assert(productName == "osea-v5");
static_assert(producerName == "© OpenStreetMap contributors");
static_assert(spelling(Attribute::KScaleMinimum) == "scaleMinimum");
static_assert(spelling(Source::KName) == "name");
void check(bool ok) {
  if (!ok)
    throw std::runtime_error("unexpected v5 result");
}
template <class F> void reject(F f) {
  try {
    f();
  } catch (const std::exception &) {
    return;
  }
  throw std::runtime_error("accepted invalid v5 data");
}
int main(int argc, char **argv) try {
  check(argc == 2);
  check(packUrl({151, -34, 151.25, -33.75}, "x").ends_with(
      "/tiles-australia-v5-s45-e150/x"));
  check(packUrl({139.75, 35.5, 140, 35.75}, "x").ends_with(
      "/tiles-japan-v5-n30-e135/x"));
  check(packUrl({2.25, 48.75, 2.5, 49}, "x").ends_with(
      "/tiles-europe-v5-n45-e0/x"));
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
  auto empty = Json::array();
  Json strings = {"Custom:名", "Ångström / العربية", "arbitrary", "other",
                  "Building", "osea:coLocated"};
  Json literal = {0, 0};
  Json row = Json::array(
      {"n1",
       289,
       Json::array({105, nullptr, literal, Json::array({false, 5.25})}),
       {58, -2},
       {1026, "n1/Light"},
       1700000000,
       {2, 3},
       true,
       {{0, 2, 3}},
       empty,
       {63, 1}});
  auto write = [&](const Json &feature, unsigned version = 5,
                   bool mixed = false, unsigned views = detailViews,
                   Json surfacePath = Json::binary({1, 4, 4, 2}),
                   Json mask = Json::binary({})) {
    Json surface = Json::array({"water",
                                literal,
                                empty,
                                empty,
                                empty,
                                empty,
                                nullptr,
                                false,
                                {{0, 1, 1}},
                                empty,
                                empty});
    std::ofstream file(t.file, std::ios::binary);
    auto put = [&](uint32_t n, unsigned bytes = 4) {
      while (bytes--) {
        file.put(char(n));
        n >>= 8;
      }
    };
    auto bbox = [&] {
      for (int n : {0, 0, 2500000, 2500000})
        put(n);
    };
    file.write("OSEA", 4);
    put(version, 2);
    put(views, 2);
    bbox();
    put(2);
    std::string payload;
    for (unsigned i = 0; i < 2; ++i) {
      const auto &r = i ? feature : surface;
      auto path = i ? Json::binary({1, 4, 8, 6}) : surfacePath;
      if (r[8].is_binary())
        path = r[8];
      auto main = Json::array(
          {r[0], r[1], r[2], r[3], r[4], r[6], r[7], path, Json::binary({0})});
      auto detail = Json::array({r[10], i ? r[5] : Json(nullptr)});
      auto raw =
          Json::to_cbor(Json::array({mixed && i ? 4 : 5, strings,
                                     Json::array({main}), i ? Json::binary({}) : mask}));
      auto info =
          Json::to_cbor(Json::array({5, strings, Json::array({detail})}));
      auto compress = [](const auto &bytes) {
        std::string z(ZSTD_compressBound(bytes.size()), 0);
        auto len =
            ZSTD_compress(z.data(), z.size(), bytes.data(), bytes.size(), 1);
        check(!ZSTD_isError(len));
        z.resize(len);
        return z;
      };
      auto z = compress(raw), extra = compress(info);
      put(i, 1);
      put(blockViews(views, i * 10000), 1);
      put(1, 2);
      put(i * 10000);
      bbox();
      put(124 + payload.size());
      put(z.size() + extra.size());
      put(raw.size() + info.size());
      put(z.size());
      put(raw.size());
      put(i * 10000);
      payload += z + extra;
    }
    file << payload;
  };
  write(row);
  auto verifyTile = [&] { verify(t); };
  verifyTile();
  Query q;
  q.surfaces = false;
  auto stats = read(t, q, [](Feature &&f) {
    check(f.classCode == Class::KBuilding &&
          f.associations.at(0).code == vocabulary::Association::KOsea_coLocated);
    check(f.type == "Building" && f.attributes.at("scaleMinimum") == 10000);
    check(f.attributes.at("featureName").is_null() &&
          !f.attributes.contains("absent"));
    check(f.attributes.at("Custom:名").at(1) == 5.25 &&
          f.source.at("name") == "Ångström / العربية");
    check(f.associations.at(0).type == "osea:coLocated" &&
          f.anchor->lonE7 == 2 && f.ownsSymbol);
    check(f.provenance == 1700000000 && f.source.at("highway") == "motorway");
  });
  check(stats.blocks == 1 && stats.features == 1);
  Query core = q;
  core.inspection = false;
  auto fast = read(t, core, [](Feature &&f) {
    check(f.provenance.is_null() &&
          f.source.at("name") == "Ångström / العربية" &&
          f.geometry[0].points[0] == Point{2, 3});
  });
  check(fast.features == 1 && fast.decoded < stats.decoded &&
        fast.compressed < stats.compressed);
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
    write(row, 5, false, detailViews);
    verify(approach);
    auto surface = read(approach, {}, [](Feature &&) {});
    check(surface.blocks == 1);
    Limits budget;
    budget.totalBytes = surface.decoded;
    reject([&] { verify(approach, budget); });
    for (bool coreDamage : {true, false}) {
      write(row, 5, coreDamage, detailViews);
      if (!coreDamage) {
        std::fstream bad(t.file, std::ios::binary | std::ios::out | std::ios::in);
        bad.seekp(-5, std::ios::end);
        bad.put(char(0xff));
      }
      check(read(approach, {}, [](Feature &&) {}).blocks == 1);
      reject([&] { verify(approach); });
    }
    auto harbor = tileIdentity("b5_0_0.osea");
    harbor.file = t.file;
    harbor.featureCount = 1;
    const auto point = Json::binary({1, 4, 4, 2});
    write(row, 5, false, detailViews, point, Json::binary({1}));
    verify(approach);
    verify(harbor);
    check(read(approach, {}, [](Feature &&f) {
      check(f.geometry.front().points == std::vector<Point>{{1, 1}});
    }).features == 1);
    write(row, 5, false, detailViews, point, Json::binary({0}));
    reject([&] { verify(approach); });
    reject([&] { verify(harbor); });
    // Clear the second vertex. Its negative longitude is outside this tile
    // even though the remaining four vertices form an in-bounds triangle.
    const auto ring = Json::binary({1, 22, 4, 2, 6, 0, 16, 0, 6, 4, 0, 3});
    write(row, 5, false, detailViews, ring, Json::binary({29}));
    reject([&] { verify(approach); });
    reject([&] { verify(harbor); });
  }
  for (auto bytes :
       {Json::binary({1, 9, 1, 4}), Json::binary({1, 4, 8}),
        Json::binary({1, 4, 8, 6, 1}), Json::binary({1, 4, 136, 0, 6})}) {
    auto bad = row;
    bad[8] = bytes;
    write(bad);
    reject(verifyTile);
  }
  auto escaped = row;
  escaped[1] = Json::array({0, 4});
  escaped[4][0] = Json::array({0, 5});
  write(escaped);
  read(t, q, [](Feature &&f) {
    check(f.classCode == Class::KBuilding &&
          f.associations.at(0).code == vocabulary::Association::KOsea_coLocated);
  });
  escaped[1] = literal;
  escaped[4][0] = literal;
  write(escaped);
  read(t, q, [](Feature &&f) {
    check(f.classCode == Class::Literal && f.type == "Custom:名" &&
          f.associations.at(0).code == vocabulary::Association::Literal &&
          f.associations.at(0).type == "Custom:名");
  });
  write(row);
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
  auto shared = row;
  shared[8] = Json::binary({1, 13, 5, 1, 3});
  auto bank = Json::binary({1, 13, 4, 2, 4, 2, 4, 2});
  write(shared, 5, false, detailViews | 256, bank);
  verifyTile();
  auto selected = read(t, core, [](Feature &&f) {
    check(f.geometry.at(0).points ==
          std::vector<Point>{{3, 3}, {2, 2}, {1, 1}});
  });
  check(selected.blocks == 2 && selected.features == 1);
  write(shared, 5, false, detailViews, bank);
  reject(verifyTile);
  shared[8] = Json::binary({1, 13, 3, 1, 3});
  write(shared, 5, false, detailViews | 256, bank);
  reject(verifyTile);
  shared[5] = Json::array({1, 0, 123, empty});
  shared[8] = row[8];
  write(shared);
  reject(verifyTile);
  write(row, 4);
  reject(verifyTile);
  write(row, 5, true);
  reject(verifyTile);
  q.features = false;
  q.surfaces = true;
  check(read(t, q, [](Feature &&) {}).blocks == 1);
  for (auto path : {"/1", "/2/0", "/3/0", "/3/1", "/4/0", "/10/0"}) {
    auto bad = row;
    bad.at(Json::json_pointer(path)) = 65535;
    write(bad);
    reject(verifyTile);
  }
  for (const auto &code : {Json(0), Json(-1), Json(4.5), Json::array({0, 6}),
                           Json::array({2, 1})}) {
    auto bad = row;
    bad[1] = code;
    write(bad);
    reject(verifyTile);
  }
  for (const auto &attributes : {Json::array({105}), Json::array({53, 10000}),
                                 Json::array({105, 1, 105, 2})}) {
    auto bad = row;
    bad[2] = attributes;
    write(bad);
    reject(verifyTile);
  }
  std::filesystem::remove(t.file);
  return 0;
} catch (const std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
