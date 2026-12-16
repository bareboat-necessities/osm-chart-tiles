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
static_assert(frozen(reasonNames, 8) == 0x966eeb0320a7b092ULL);
static_assert(uint8_t(Producer::OpenStreetMap) == 1);
static_assert(uint8_t(Product::EuropeanCharts) == 1);
static_assert(productName == "osea-v3");
static_assert(producerName == "© OpenStreetMap contributors");
static_assert(spelling(Attribute::KScaleMinimum) == "scaleMinimum");
static_assert(spelling(Source::KName) == "name");
void check(bool ok) {
  if (!ok)
    throw std::runtime_error("unexpected v3 result");
}
template <class F> void reject(F f) {
  try {
    f();
  } catch (const std::exception &) {
    return;
  }
  throw std::runtime_error("accepted invalid v3 data");
}
int main(int argc, char **argv) try {
  check(argc == 2);
  auto t = tileIdentity("b6_0_0.osea");
  t.file = std::filesystem::path(argv[1]) / t.id;
  auto empty = Json::array();
  Json strings = {"Custom:名", "Ångström / العربية", "arbitrary", "other",
                  "Building", "osea:coLocated"};
  Json literal = {0, 0};
  Json row = Json::array(
      {"n1",
       289,
       Json::array({105, nullptr, literal, Json::array({false, 5.25})}),
       {58, 1},
       {1026, "n1/Light"},
       {123, 42},
       {2, 3},
       true,
       {{0, 2, 3}},
       empty,
       {950, 12}});
  auto write = [&](const Json &feature, unsigned version = 3,
                   bool mixed = false) {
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
                                {0, 2}});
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
    put(6, 2);
    bbox();
    put(2);
    std::string payload;
    for (unsigned i = 0; i < 2; ++i) {
      Json rows = Json::array({i ? feature : surface});
      auto raw = Json::to_cbor(mixed && i ? Json::array({strings, rows})
                                          : Json::array({3, strings, rows}));
      std::string z(ZSTD_compressBound(raw.size()), 0);
      auto len = ZSTD_compress(z.data(), z.size(), raw.data(), raw.size(), 1);
      check(!ZSTD_isError(len));
      put(i, 2);
      put(1, 2);
      put(i * 10000);
      bbox();
      put(100 + payload.size());
      put(len);
      put(raw.size());
      payload.append(z.data(), len);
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
    check(f.visibilityReason == "waterfront footprint base 8 neighbours 0 rank "
                                "0 extent 12m range 0.000000NM");
  });
  check(stats.blocks == 1 && stats.features == 1);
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
  write(row, 2);
  reject(verifyTile);
  write(row, 3, true);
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
