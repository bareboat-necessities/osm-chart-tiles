// Copyright (c) 2026 Mikhail Grushinskiy
#include <osea/reader.hpp>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
using namespace osea;

static bool intersects(const Bounds &a, const Bounds &b) {
  return a[0] <= b[2] && a[1] <= b[3] && b[0] <= a[2] && b[1] <= a[3];
}
static void check(bool ok, int line = __builtin_LINE()) {
  if (!ok) throw std::runtime_error("catalog check failed at line " + std::to_string(line));
}
// A depth reference must agree with the header of its source.
static void depthReferences(const char *headers) {
  namespace fs = std::filesystem;
  const auto file = fs::temp_directory_path() / ("osea-catalog-query-" + std::to_string(std::random_device{}()) + ".json");
  const std::string sha(64, 'a'), depth(64, 'b'), pack = sha + ".pack", id = "survey";
  const Json model = {{"dataset", id}, {"units", "m"}, {"datum", "MSL"}, {"kind", "modeled"}};
  const Json base = {
      {"format", 7}, {"schema", 7}, {"coveragePolicy", 3}, {"bands", bandTable()},
      {"releases", {{"charts", "https://example.org/tiles-"}, {"catalog", "https://example.org/catalog/"}}},
      {"assets", {{pack, {{"sha256", sha}, {"bytes", 64}, {"band", 4}}}}},
      {"hydrography", {{id, model}}},
      {"tiles", Json::array({{{"id", "b4_0_500000000.osea"}, {"pack", pack}, {"length", 64}, {"sha256", sha},
                              {"features", {0, 0}},
                              {"depth", {{"sha256", depth}, {"bytes", 4u << 20}, {"source", id}, {"datum", "MSL"}}}}})}};
  auto opens = [&](const char *path, Json value) {
    auto j = base;
    j[Json::json_pointer(path)] = std::move(value);
    std::ofstream(file) << j;
    try {
      return Catalog::open(file).tiles.at(1).depthSource == id;
    } catch (const std::exception &) {
      return false;
    }
  };
  check(opens("/format", 7));
  check(!opens("/tiles/0/depth/bytes", (4u << 20) + 1));
  // Surveys hold real measurements and can be larger.
  auto survey = base;
  survey["hydrography"][id]["kind"] = "survey";
  survey["tiles"][0]["depth"]["bytes"] = (4u << 20) + 1;
  std::ofstream(file) << survey;
  check(Catalog::open(file).tiles.size() == 2);
  check(!opens("/hydrography/survey/datum", "LAT"));
  check(!opens("/hydrography/survey/units", "ft"));
  check(!opens("/hydrography/survey/dataset", "another"));
  check(!opens("/hydrography", Json::object()));
  // The published survey headers have no field for their own ID.
  const auto surveys = Json::parse(std::ifstream(headers));
  check(surveys.size() == 2);
  for (const auto &[key, header] : surveys.items()) {
    check(!header.contains("dataset"));
    auto j = base;
    j["hydrography"] = {{key, header}};
    j["tiles"][0]["depth"]["source"] = key;
    std::ofstream(file) << j;
    check(Catalog::open(file).tiles.at(1).depthSource == key);
  }
  fs::remove(file);
}
int main(int argc, char **argv) {
  check(argc == 2);
  depthReferences(argv[1]);
  Catalog catalog;
  // 10,000 physical detail cells, two views each and long sector reach.
  for (int i = 0; i < 10000; ++i) {
    auto x = -100 + i % 200;
    auto y = 140 + i / 200;
    Bounds b{x / 4., y / 4., (x + 1) / 4., (y + 1) / 4.};
    for (unsigned band = 4; band <= bands.size(); ++band) {
      Tile t;
      t.id = std::to_string(i) + "/" + std::to_string(band);
      t.bounds = t.display = b;
      if (i % 91 == 0) {
        t.display[0] -= 3;
        t.display[3] += 2;
      }
      t.band = band;
      t.viewMask = detailViews;
      catalog.tiles.push_back(t);
    }
  }
  for (unsigned band = 1; band <= 3; ++band) {
    Tile t;
    t.id = "b" + std::to_string(band);
    t.bounds = t.display = {-45,15,75,75};
    t.band = band;
    t.viewMask = bandBit(band);
    catalog.tiles.push_back(t);
  }
  auto linear = [&](Bounds b, unsigned scale, bool display) {
    std::vector<Tile> results;
    for (const auto &t : catalog.tiles)
      if (t.band == bandForScale(scale) &&
          intersects(b, display ? t.display : t.bounds)) results.push_back(t);
    return results;
  };
  auto started = std::chrono::steady_clock::now();
  catalog.rebuildIndex();
  auto millis = [](auto t) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now()-t).count();
  };
  std::cout << "Index build ms " << millis(started) << ", logical tiles " << catalog.tiles.size() << '\n';
  struct Request {Bounds bounds; unsigned scale; bool display;};
  std::vector<Request> cases;
  std::mt19937 rng(42);
  constexpr auto detailCount = bands.size() - 3;
  for (size_t i = 0; i < 2500; ++i) {
    double x = -30 + (rng()%600)/10., y=30+(rng()%250)/10.;
    cases.push_back({{x,y,x+.3,y+.2},bands.at(3 + i % detailCount).scale,
                     bool((i / detailCount) % 2)});
  }
  for (auto &b : bands)
    for (bool display : {true,false}) {
      cases.push_back({{-180,-90,180,90},b.scale,display});
      cases.push_back({{0,40,0,40},b.scale,display});
    }
  cases.push_back({{-28,35,-28,35},0,true});
  double indexedMs=0, linearMs=0;
  for (const auto &q : cases) {
    auto t = std::chrono::steady_clock::now();
    auto a = catalog.query(q.bounds,q.scale,q.display);
    indexedMs += millis(t);
    t = std::chrono::steady_clock::now();
    auto b = linear(q.bounds,q.scale,q.display);
    linearMs += millis(t);
    check(a.size()==b.size());
    for (size_t i=0;i<a.size();++i) check(a[i].id==b[i].id);
  }
  std::cout << cases.size() << " matching queries, indexed " << indexedMs
            << " ms, linear " << linearMs << " ms, speedup " << linearMs/indexedMs << "x\n";
}
