#include <osea/reader.hpp>
#include <algorithm>
#include <chrono>
#include <iostream>
#include <random>
#include <stdexcept>
using namespace osea;

static bool intersects(const Bounds &a, const Bounds &b) {
  return a[0] <= b[2] && a[1] <= b[3] && b[0] <= a[2] && b[1] <= a[3];
}
static void check(bool ok) {
  if (!ok) throw std::runtime_error("catalog index disagrees with linear query");
}
int main() {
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
