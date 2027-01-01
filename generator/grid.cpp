// Copyright (c) 2026 Mikhail Grushinskiy
#include "pipeline.hpp"
#include <deque>
#include <gdal.h>
#include <gdal_alg.h>
#include <ogr_api.h>
namespace chart {
namespace {
using Dataset = std::unique_ptr<void, decltype(&GDALClose)>;
Dataset open(const File &p) {
  Dataset ds(GDALOpenEx(p.c_str(), GDAL_OF_VECTOR, nullptr, nullptr, nullptr),
             GDALClose);
  check(bool(ds), "cannot open " + p.string());
  return ds;
}
void features(const File &path, Box b, auto visit) {
  auto d = open(path);
  auto layer = GDALDatasetGetLayer(d.get(), 0);
  OGR_L_SetSpatialFilterRect(layer, b[0], b[1], b[2], b[3]);
  while (auto f = OGR_L_GetNextFeature(layer)) {
    std::unique_ptr<void, decltype(&OGR_F_Destroy)> holder(f, OGR_F_Destroy);
    auto g = OGR_F_GetGeometryRef(f);
    if (g)
      visit(f, g);
  }
}
set<Cell> coastMask(File cache, const J &p) {
  (void)basemap(cache);
  Box b = p.at("bounds");
  int w = (b[2] - b[0]) * 32, h = (b[3] - b[1]) * 32;
  Dataset map(
      GDALCreate(GDALGetDriverByName("MEM"), "", w, h, 1, GDT_Byte, nullptr),
      GDALClose);
  double transform[] = {b[0], 1. / 32, 0, b[1], 0, 1. / 32};
  check(map && GDALSetGeoTransform(map.get(), transform) == CE_None,
        "raster creation");
  auto low = open(cache / "shp/basemap_low.shp");
  auto layer = GDALDatasetGetLayer(low.get(), 0);
  int band = 1;
  double one = 1;
  check(GDALRasterizeLayers(map.get(), 1, &band, 1, &layer, nullptr, nullptr,
                            &one, nullptr, nullptr, nullptr) == CE_None,
        "Low mask");
  Bytes mask(w * h);
  check(GDALRasterIO(GDALGetRasterBand(map.get(), 1), GF_Read, 0, 0, w, h,
                     mask.data(), w, h, GDT_Byte, 0, 0) == CE_None,
        "Low raster");
  std::deque<Cell> queue;
  auto push = [&](int x, int y) {
    if (x >= 0 && y >= 0 && x < w && y < h && !mask[y * w + x]) {
      queue.push_back({x, y});
      mask[y * w + x] = 2;
    }
  };
  for (XY xy : p.at("seaSeeds"))
    push((xy[0] - b[0]) * 32, (xy[1] - b[1]) * 32);
  int width = w / 8;
  Bytes marine(width * h / 8);
  while (!queue.empty()) {
    auto [x, y] = queue.front();
    queue.pop_front();
    marine[y / 8 * width + x / 8] = 1;
    for (int i = -1; i <= 1; ++i)
      for (int j = -1; j <= 1; ++j)
        push(x + i, y + j);
  }
  set<Cell> shore;
  auto vertices = [&](auto &self, OGRGeometryH g) -> void {
    for (int i = 0; i < OGR_G_GetGeometryCount(g); ++i)
      self(self, OGR_G_GetGeometryRef(g, i));
    int count = OGR_G_GetPointCount(g);
    vector<XY> pts(count);
    if (!count)
      return;
    OGR_G_GetPoints(g, &pts[0][0], sizeof(XY), &pts[0][1], sizeof(XY), nullptr,
                    0);
    for (auto [x, y] : pts) {
      if (x < b[0] || x >= b[2] || y < b[1] || y >= b[3] ||
          std::abs(std::abs(y - std::round(y)) - .0005) <= 1e-9)
        continue;
      int a = (x - b[0]) * 4, z = (y - b[1]) * 4;
      bool wet = false;
      for (int i = std::max(0, a - 1); i <= std::min(a + 1, width - 1) && !wet;
           ++i)
        for (int j = std::max(0, z - 1); j <= std::min(z + 1, h / 8 - 1); ++j)
          wet |= marine[j * width + i];
      if (wet)
        shore.insert({int(floor(x * 4)), int(floor(y * 4))});
    }
  };
  features(cache / "shp/basemap_full.shp", b,
           [&](auto, auto g) { vertices(vertices, g); });
  auto controls = cfg("europe");
  for (string name : p.at("retainWindows"))
    cells(controls.at("regions").at(name).at("view").get<Box>(),
          [&](Cell c) { shore.insert(c); });
  return shore;
}
set<Cell> inlandMask(File cache, const J &p) {
  auto &rule = p.at("selection");
  auto envelope = polygon(rule.at("envelope").get<vector<XY>>());
  set<Cell> work;
  for (Box b : p.at("windows"))
    cells(b, [&](Cell c) { work.insert(c); });
  auto also = rule.at("also").get<set<string>>();
  for (string name : {"rivers_lake_centerlines", "lakes"}) {
    auto path = cache / (name + ".zip");
    check(digest(path) == str(rule, name), "mask hash");
    features(
        "/vsizip/" + fs::absolute(path).string(), extent(envelope.get()),
        [&](auto f, auto data) {
          auto field = [&](const char *k) {
            int i = OGR_F_GetFieldIndex(f, k);
            return i < 0 ? string() : string(OGR_F_GetFieldAsString(f, i));
          };
          if (std::stoi(field("scalerank")) > rule.at("maxRank").get<int>() &&
              !also.contains(field("name")) && !also.contains(field("name_en")))
            return;
          Bytes buf(OGR_G_WkbSize(data));
          check(OGR_G_ExportToWkb(data, wkbNDR, buf.data()) == OGRERR_NONE,
                "invalid mask");
          auto g = fromWkb(buf);
          if (!valid(g.get()))
            g = take(GEOSMakeValid_r(ctx(), g.get()));
          auto cut = take(GEOSIntersection_r(ctx(), g.get(), envelope.get()));
          if (empty(cut.get()))
            return;
          auto shape = take(
              GEOSBuffer_r(ctx(), cut.get(), rule.at("marginDegrees"), 16));
          cells(extent(shape.get()), [&](Cell c) {
            if (intersects(shape.get(), rect(bounds(c[0], c[1])).get()))
              work.insert(c);
          });
        });
  }
  auto coast = cfg("coast-grid");
  for (auto &row : coast.at("coverage"))
    for (auto &run : row.at(1))
      for (int x = run.at(1); x < run.at(2).get<int>(); ++x)
        work.erase({x, run.at(0)});
  return work;
}
} // namespace
void grid(const File &cache, const File &target, bool inland, const vector<File> &evidence, bool additions) {
  GDALAllRegister();
  auto coast = cfg("coast"), p = inland ? cfg("inland") : coast;
  auto work = additions ? set<Cell>{} : inland ? inlandMask(cache, p) : coastMask(cache, p);
  // Optional discovery manifests contain geometry-supported cells only.
  // Regional PBFs can have incomplete border relations: keep the explicit
  // ingestion and reference audit instead of treating them as complete.
  // The pinned grid still assigns every cell through the Geofabrik index.
  J discovery = J::array();
  for (const auto &file : evidence) {
    auto source = readJson(file);
    check(source.at("schema") == 1 && source.at("bounds") == J(Box{-45,15,75,75}),
          "invalid discovery evidence");
    for (const auto &row : source.at("cells")) {
      Cell cell = row.at(0);
      unsigned classes = row.at(1);
      check(classes >= 1 && classes <= 3 && cell[0] >= -180 && cell[0] < 300 &&
                cell[1] >= 60 && cell[1] < 300, "invalid discovery cell");
      if (classes & (inland ? 1 : 2)) work.insert(cell);
    }
    J provenance = {{"sha256", source.at("sha256")}, {"evidenceSha256", digest(file)},
                    {"cells", source.at("cells").size()}, {"ingest", source.at("ingest")}};
    for (auto key : {"source", "url", "sourceSha256", "references"})
      if (source.contains(key))
        provenance[key] = source.at(key);
    discovery.push_back(std::move(provenance));
  }
  string docDestinations;
  if (additions) {
    check(inland, "inland grid required");
    // Manually selected boating areas use the same padded extract
    // intersections as discovery. Do not create new owners for old cells.
    if (fs::exists(config / "inland-destinations.json")) {
      auto destinations = cfg("inland-destinations");
      for (const auto &area : destinations)
        for (const auto &c : area.get<vector<Cell>>()) {
          check(c[0] >= -180 && c[0] < 300 && c[1] >= 60 && c[1] < 300,
                "invalid destination");
          work.insert(c);
        }
      docDestinations = digest(config / "inland-destinations.json");
    }
    check(!docDestinations.empty() || !evidence.empty(),
          "missing inland selection");
  }
  if (inland) {
    for (auto key : {"coast-grid", "inland-grid"}) {
      if (!additions && string(key) == "inland-grid")
        continue;
      auto baseline = cfg(key);
      for (const auto &row : baseline.at("coverage"))
        for (const auto &run : row.at(1))
          for (int x = run.at(1); x < run.at(2).get<int>(); ++x)
            work.erase({x, run.at(0)});
    }
  }
  set<string> needed;
  for (auto &v : coast.at("sourceGroups"))
    for (string k : v)
      needed.insert(k);
  set<string> extra;
  if (inland) {
    extra = p.at("additionalSources").get<set<string>>();
    needed.insert(extra.begin(), extra.end());
  }
  auto idx = cache / "geofabrik.json";
  auto data = readJson(idx);
  J doc = {{"indexSha256", digest(idx)}, {"policySha256", signature(p)}, {"coverage", J::array()}};
  if (!docDestinations.empty())
    doc["destinationsSha256"] = docDestinations;
  if (!discovery.empty()) doc["discovery"] = std::move(discovery);
  struct Source {
    Box b;
    Geo g;
  };
  map<string, Source> inputs;
  std::unique_ptr<GEOSGeoJSONReader, void (*)(GEOSGeoJSONReader *)> reader(
      GEOSGeoJSONReader_create_r(ctx()),
      [](auto r) { GEOSGeoJSONReader_destroy_r(ctx(), r); });
  for (auto &f : data.at("features")) {
    auto &prop = f.at("properties");
    string k = prop.at("id");
    if (!needed.contains(k))
      continue;
    string url = prop.at("urls").at("pbf");
    check(url.starts_with("https://download.geofabrik.de/") &&
              url.ends_with("-latest.osm.pbf"),
          "unexpected source");
    auto shape = take(GEOSGeoJSONReader_readGeometry_r(
        ctx(), reader.get(), f.at("geometry").dump().c_str()));
    if (!valid(shape.get()))
      shape = take(GEOSMakeValid_r(ctx(), shape.get()));
    check(
        inputs.emplace(k, Source{extent(shape.get()), std::move(shape)}).second,
        "duplicate source");
    if (!inland || extra.contains(k))
      doc["urls"][k] = url;
  }
  check(inputs.size() == needed.size(), "incomplete Geofabrik index");
  map<Names, vector<Cell>> groups;
  set<string> used;
  for (auto c : work) {
    auto b = bounds(c[0], c[1]);
    double d = coast.at("contextDegrees");
    auto padded = pad(b, d, d);
    auto small = rect(b), large = rect(padded);
    bool hit = false;
    Names names;
    for (auto &[key, s] : inputs)
      if (touches(s.b, padded) && intersects(s.g.get(), large.get())) {
        hit = hit || intersects(s.g.get(), small.get());
        names.push_back(key);
      }
    // A mapped feature just outside the extract polygon can still be in
    // its padded input. Do not discard that cell before checking the data.
    if (hit || (!evidence.empty() && !names.empty())) {
      groups[names].push_back({c[1], c[0]});
      used.insert(names.begin(), names.end());
    }
  }
  if (additions)
    doc.erase("urls");
  else
    for (auto &k : keys(doc.at("urls")))
      check(used.contains(k), "unused source " + k);
  for (auto &[names, coords] : groups) {
    std::sort(coords.begin(), coords.end());
    J runs = J::array();
    for (auto [y, x] : coords) {
      if (!runs.empty() && runs.back()[0] == y && runs.back()[2] == x)
        runs.back()[2] = x + 1;
      else
        runs.push_back({y, x, x + 1});
    }
    doc["coverage"].push_back({names, runs});
  }
  save(target, serial(doc));
}
} // namespace chart
