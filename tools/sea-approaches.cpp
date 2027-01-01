// Copyright (c) 2026 Mikhail Grushinskiy
// Offline refresh tool. Build with GDAL and nlohmann/json (see README).
#include <algorithm>
#include <array>
#include <deque>
#include <fstream>
#include <gdal.h>
#include <gdal_alg.h>
#include <iostream>
#include <memory>
#include <nlohmann/json.hpp>
#include <set>

using Cell = std::pair<int, int>;
using Cells = std::set<Cell>;
using Json = nlohmann::json;
Json read(std::string file) {
  return Json::parse(std::ifstream("config/" + file + ".json"));
}

// Rasterize in degrees with the origin at the southwest corner of the
// public envelope. Visit wet pixels connected to any configured sea seed.
void flood(std::string path, int res, const Cells &grid, Cells &out) {
  int w = 120 * res, h = 60 * res;
  using Dataset = std::unique_ptr<void, decltype(&GDALClose)>;
  Dataset ds(
      GDALCreate(GDALGetDriverByName("MEM"), "", w, h, 1, GDT_Byte, nullptr),
      GDALClose);
  double tr[] = {-45., 1. / res, 0., 15., 0., 1. / res};
  Dataset source(
      GDALOpenEx(path.c_str(), GDAL_OF_VECTOR, nullptr, nullptr, nullptr),
      GDALClose);
  if (!ds || !source || GDALSetGeoTransform(ds.get(), tr) != CE_None)
    throw std::runtime_error("Cannot open " + path);
  auto layer = GDALDatasetGetLayer(source.get(), 0);
  int band = 1;
  double one = 1;
  if (!layer ||
      GDALRasterizeLayers(ds.get(), 1, &band, 1, &layer, nullptr, nullptr, &one,
                          nullptr, nullptr, nullptr) != CE_None)
    throw std::runtime_error("Cannot rasterize " + path);
  std::vector<unsigned char> a(w * h);
  if (GDALRasterIO(GDALGetRasterBand(ds.get(), 1), GF_Read, 0, 0, w, h,
                   a.data(), w, h, GDT_Byte, 0, 0) != CE_None)
    throw std::runtime_error("Cannot read raster");
  std::deque<int> queue;
  auto add = [&](int x, int y) {
    if (x >= 0 && y >= 0 && x < w && y < h && !a[x + y * w]) {
      a[x + y * w] = 2;
      queue.push_back(x + y * w);
    }
  };
  auto seeds = read("coast").at("seaSeeds");
  for (auto p : seeds.get<Cells>())
    add((p.first + 45) * res, (p.second - 15) * res);
  while (!queue.empty()) {
    int k = queue.front();
    queue.pop_front();
    for (int i = -1; i <= 1; i++)
      for (int j = -1; j <= 1; j++)
        add(k % w + i, k / w + j);
  }
  int step = res / 4;
  for (auto [x, y] : grid) {
    int first = (x + 180) * step + (y - 60) * step * w;
    for (int i = 0; i < step; i++) {
      auto row = a.begin() + first + i * w;
      if (std::find(row, row + step, 2) != row + step) {
        out.emplace(x, y);
        break;
      }
    }
  }
}
int main(int argc, char **argv) try {
  if (argc != 2)
    throw std::runtime_error("Usage: sea-approaches CACHE");
  GDALAllRegister();
  Cells grid, keep;
  auto coverage = read("coverage"), mask = read("detail-exclusions");
  for (auto &[y, runs] : coverage.items())
    for (auto range : runs)
      for (int x = range.at(0); x <= range.at(1).get<int>(); x++)
        grid.emplace(x, std::stoi(y));
  for (auto key : {"DEU", "RUS", "inland"})
    for (auto p : mask.at(key).get<Cells>())
      grid.erase(p);
  std::string dir = std::string(argv[1]) + "/shp/";
  flood(dir + "basemap_high.shp", 128, grid, keep);
  flood(dir + "basemap_full.shp", 256, grid, keep);
  // Stop the Dnipro above the lower estuary. A continuous raster path
  // through upstream reservoirs is not evidence of an open passage.
  std::erase_if(keep, [](Cell c) {
    auto [x, y] = c;
    return x >= 131 && x < 144 && y >= 187 && y < 200;
  });
  // Keep both offshore edge cells cut off from seeds by the envelope.
  for (Cell p : Cells{{-180, 241}, {-53, 108}})
    if (grid.contains(p))
      keep.insert(p);
  // Restore selected approaches and lock/canal connections the raster
  // can miss, bounded by the existing grid. W,S inclusive and E,N exclusive.
  const std::array<double, 4> approaches[] = {
      {28, 45, 29.75, 45.5},        // Danube
      {30, 46.25, 30.75, 46.75},    // Dniester
      {32.25, 46.5, 33, 46.75},     // Kherson
      {24, 56.75, 24.5, 57.25},     // Riga
      {30, 59.75, 30.75, 60.25},    // Neva
      {40.25, 64.25, 41, 64.75},    // Dvina
      {-0.5, 51.25, 0.5, 51.75},    // Thames
      {0.25, 49.25, 1.25, 49.75},   // Seine
      {-2, 47, -1.5, 47.5},         // Loire
      {-0.75, 44.75, -0.25, 45.25}, // Gironde
      {4.5, 43.25, 5, 44},          // Rhone
      {-6.5, 36.75, -5.75, 37.5},   // Guadalquivir
      {9.25, 53.25, 10.25, 54},     // Elbe
      {9, 54, 10.25, 54.5},         // Kiel
      {8.25, 53, 9, 53.75},         // Weser
      {14.25, 53.25, 14.75, 54},    // Oder
      {18.5, 54, 19.25, 54.5},      // Vistula
      {11.75, 57.5, 12.25, 58.25},  // Gota
      {10.75, 59.5, 11, 59.75},     // Oslofjord east shore
      {4, 51, 4.5, 51.5},           // Scheldt
      {4.25, 51.75, 5.25, 52.25},   // Rhine
      {5.25, 52.25, 6.25, 52.75},   // IJssel
      {17.5, 59.25, 18.25, 59.5},   // Stockholm
      {-9.25, 38.5, -8.75, 39.25},  // Tagus
      {-2.75, 51.5, -2.25, 52},     // Severn
      {-1, 53.5, -0.25, 54},        // Humber
      {39, 47, 40, 47.5},           // Don
      {4.5, 51.5, 5, 51.75},        // Hollands Diep
      {9.5, 54.5, 9.75, 54.75},     // Schlei
      {10.25, 54, 10.5, 54.25},     // Kiel Bay
      {13.75, 53.75, 14, 54},       // Peene
      {-8.5, 41, -8.25, 41.25},     // Douro
      {13, 45.75, 13.25, 46},       // Tagliamento
      {9.75, 56.5, 10, 56.75},      // Randers
      {25.5, 64.75, 25.75, 65},     // Oulu
  };
  for (auto [w, s, e, n] : approaches)
    for (auto [x, y] : grid)
      if (x >= w * 4 && x < e * 4 && y >= s * 4 && y < n * 4)
        keep.emplace(x, y);
  // Fill small holes with detail on every side.
  Cells rest = grid;
  for (auto p : keep)
    rest.erase(p);
  while (!rest.empty()) {
    Cells component;
    std::deque<Cell> todo{*rest.begin()};
    rest.erase(rest.begin());
    bool enclosed = true;
    while (!todo.empty()) {
      auto [x, y] = todo.front();
      todo.pop_front();
      component.emplace(x, y);
      for (Cell p : Cells{{x - 1, y}, {x + 1, y}, {x, y - 1}, {x, y + 1}}) {
        if (!grid.contains(p))
          enclosed = false;
        if (rest.erase(p))
          todo.push_back(p);
      }
    }
    if (enclosed && component.size() <= 4)
      keep.insert(component.begin(), component.end());
  }
  // Destination cells are independent exceptions. Apply them after
  // filling small holes so they cannot expand into whole river corridors.
  auto destinations = read("inland-destinations");
  for (const auto &area : destinations)
    for (auto p : area.get<Cells>()) {
      if (!grid.contains(p))
        throw std::runtime_error("Destination outside eligible coverage");
      keep.insert(p);
    }
  for (auto p : keep)
    grid.erase(p);
  std::vector<Cell> removed(grid.begin(), grid.end());
  std::sort(removed.begin(), removed.end(), [](Cell a, Cell b) {
    return std::tie(a.second, a.first) < std::tie(b.second, b.first);
  });
  std::cout << Json(removed) << '\n';
} catch (const std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
