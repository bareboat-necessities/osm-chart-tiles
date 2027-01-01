// Copyright (c) 2026 Mikhail Grushinskiy
#include "pipeline.hpp"
#include <bit>
#include <cairo.h>
#include <libxml/parser.h>
#include <zstd.h>
namespace chart {
namespace {
xmlNode *find(xmlNode *node, string name, bool nested = false) {
  if (node)
    for (auto child = node->children; child; child = child->next) {
      if (child->type != XML_ELEMENT_NODE)
        continue;
      if (name == reinterpret_cast<const char *>(child->name))
        return child;
      if (nested)
        if (auto v = find(child, name, true))
          return v;
    }
  return nullptr;
}
string content(xmlNode *node) {
  if (!node)
    return {};
  auto p = xmlNodeGetContent(node);
  string value(reinterpret_cast<char *>(p));
  xmlFree(p);
  return value;
}
J catalogue(File file) {
  std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> doc(
      xmlReadFile(file.c_str(), nullptr, XML_PARSE_NONET), xmlFreeDoc);
  check(doc && !doc->intSubset && !doc->extSubset, "invalid feature catalogue");
  auto root = xmlDocGetRootElement(doc.get());
  check(content(find(root, "versionNumber")) == "2.1.0", "wrong FC edition");
  auto names = policy.at("additionalClasses").get<set<string>>();
  for (string mark : policy.at("marks"))
    if (!mark.starts_with("osea:"))
      names.insert(mark);
  J result;
  for (auto group = root->children; group; group = group->next)
    for (auto node = group->children; node; node = node->next) {
      auto id = content(find(node, "code"));
      if (!names.contains(id))
        continue;
      result[id] = J::object();
      for (auto item = node->children; item; item = item->next) {
        auto attr = find(item, "attribute");
        if (!attr)
          continue;
        auto ref = xmlGetProp(attr, BAD_CAST "ref");
        check(ref, "missing attribute reference");
        string name(reinterpret_cast<char *>(ref));
        xmlFree(ref);
        int lo = std::stoi(content(find(item, "lower", true)));
        if (!lo && !one(name, {"waterLevelEffect",
                               "valueOfSounding",
                               "restriction",
                               "communicationChannel",
                               "categoryOfHarbourFacility",
                               "categoryOfSmallCraftFacility",
                               "categoryOfRestrictedArea",
                               "categoryOfShorelineConstruction",
                               "signalPeriod",
                               "signalGroup",
                               "majorLight",
                               "colour",
                               "valueOfNominalRange",
                               "topmark",
                               "sectorLimit",
                               "openingBridge",
                               "featureName",
                               "nameUsage",
                               "scaleMinimum",
                               "function",
                               "categoryOfAirportAirfield",
                               "categoryOfFortifiedStructure",
                               "categoryOfLandRegion",
                               "categoryOfLandmark",
                               "categoryOfRoad",
                               "natureOfSurface",
                               "categoryOfAnchorage",
                               "categoryOfMilitaryPracticeArea",
                               "categoryOfMooringArea",
                               "categoryOfDumpingGround",
                               "categoryOfFence",
                               "categoryOfGate",
                               "categoryOfOffshorePlatform",
                               "categoryOfOffshoreProductionArea",
                               "categoryOfSiloTank",
                               "categoryOfSlope",
                               "categoryOfCable",
                               "categoryOfCheckpoint",
                               "categoryOfDam",
                               "categoryOfObstruction",
                               "categoryOfOilBarrier",
                               "categoryOfPile",
                               "categoryOfWreck",
                               "orientationValue",
                               "categoryOfCargo",
                               "categoryOfRescueStation",
                               "horizontalClearanceFixed",
                               "horizontalClearanceLength",
                               "horizontalClearanceOpen",
                               "horizontalClearanceWidth",
                               "horizontalLength",
                               "horizontalWidth",
                               "maximumPermittedDraught",
                               "maximumPermittedVesselLength",
                               "minimumBerthDepth",
                               "periodicDateRange",
                               "referenceLocation",
                               "vesselSpeedLimit",
                               "visitorsMooring"}))
          continue;
        auto upper = content(find(item, "upper", true));
        vector<int> vals;
        if (auto list = find(item, "permittedValues"))
          for (auto v = list->children; v; v = v->next)
            if (xmlStrEqual(v->name, BAD_CAST "value"))
              vals.push_back(std::stoi(content(v)));
        result[id][name] =
            J::array({lo, upper.empty() ? 0 : std::stoi(upper), vals});
      }
    }
  for (auto &k : names)
    check(result.contains(k), "missing feature " + k);
  return result;
}
J measure(const File &src, const File &catalog) {
  auto cat = osea::source::Catalog::open(catalog);
  J result = {{"tiles", cat.tiles.size()},
              {"peakBuildKiB", 0},
              {"regionalSeconds", 0.0}};
  for (auto &f : fs::directory_iterator(src)) {
    auto name = f.path().filename().string();
    if (!name.ends_with(".report.json"))
      continue;
    auto d = readJson(f.path());
    add(result, "inputOSM", d.at("inputBytes"));
    result["peakBuildKiB"] =
        std::max(result.at("peakBuildKiB"), d.at("peakKiB"));
    result["regionalSeconds"] = result.at("regionalSeconds").get<double>() +
                                d.at("seconds").get<double>();
  }
  for (int cap : {32, 64, 128}) {
    size_t n = 0;
    auto &sizes = result["packs"][std::to_string(cap)];
    for (auto &t : cat.tiles) {
      if (n + t.length > size_t(cap) << 20) {
        sizes.push_back(n);
        n = 0;
      }
      n += t.length;
    }
    sizes.push_back(n);
  }
  std::unique_ptr<ZSTD_DCtx, decltype(&ZSTD_freeDCtx)> d(ZSTD_createDCtx(),
                                                         ZSTD_freeDCtx);
  check(!ZSTD_isError(ZSTD_DCtx_setParameter(d.get(), ZSTD_d_windowLogMax, 23)),
        "decoder limit");
  for (auto &t : cat.tiles) {
    osea::source::verify(t);
    auto data = bytes(src / t.id);
    check(hash(data) == t.sha256, "wrong measurement data");
    auto u32 = [&](size_t i) {
      size_t value = 0;
      for (int j = 3; j >= 0; --j)
        value = value * 256 + uint8_t(data.at(i + j));
      return value;
    };
    add(result, "tileBytes", t.length);
    add(result, "sections", u32(24));
    for (size_t i = 0; i < u32(24); ++i) {
      size_t p = 28 + 36 * i + 24, offset = u32(p), length = u32(p + 4),
             size = u32(p + 8);
      check(size <= (i < 5 ? osea::Limits{}.surfaceBytes : osea::Limits{}.blockBytes) &&
                offset + length <= data.size(),
            "bad benchmark section");
      Bytes raw(size), copy(size);
      check(ZSTD_decompressDCtx(d.get(), raw.data(), size, data.data() + offset,
                                length) == size,
            "benchmark frame");
      add(result, "raw", size);
      for (int level : {15, 19, 22}) {
        auto &m = result["levels"][std::to_string(level)];
        if (m.is_null())
          m = J::object();
        auto start = Clock::now();
        auto encoded = compress(raw, level);
        m["encodeSeconds"] = m.value("encodeSeconds", 0.) + seconds(start);
        add(m, "bytes", encoded.size());
        m["maxFrameWindow"] =
            std::max(m.value<size_t>("maxFrameWindow", 0), size);
        start = Clock::now();
        for (int j = 0; j < 4; ++j)
          check(ZSTD_decompressDCtx(d.get(), copy.data(), size, encoded.data(),
                                    encoded.size()) == size,
                "decoder failure");
        m["decodeMs"] = m.value("decodeMs", 0.) + seconds(start) * 250;
        check(raw == copy, "codec mismatch");
        m["decoderBytes"] = ZSTD_sizeof_DCtx(d.get());
      }
    }
  }
  return result;
}
void preview(File path, File image, Names regions) {
  auto catalog = osea::source::Catalog::open(path);
  auto &meta = catalog.metadata;
  vector<pair<string, Box>> views;
  if (regions == Names{"controls"}) {
    auto controls = cfg("europe");
    for (auto &[name, s] : controls.at("regions").items())
      views.emplace_back(name, s.at("view").get<Box>());
  } else if (meta.contains("coastalPolicy")) {
    Box box = catalog.tiles.at(0).bounds;
    for (auto &t : catalog.tiles)
      expand(box, t.bounds);
    views.emplace_back(meta.value("pilot", J(nullptr)).is_string()
                           ? str(meta, "pilot")
                           : "Europe",
                       box);
  } else {
    for (auto &[name, s] : meta.at("sources").items())
      if (regions.empty() || std::ranges::find(regions, name) != regions.end())
        views.emplace_back(name, s.at("view").get<Box>());
  }
  check(!views.empty() && views.size() <= 24, "empty or oversized preview");
  const int width = 560, height = 370;
  std::unique_ptr<cairo_surface_t, decltype(&cairo_surface_destroy)> surface(
      cairo_image_surface_create(CAIRO_FORMAT_RGB24, width * 3,
                                 height * views.size() + 32),
      cairo_surface_destroy);
  std::unique_ptr<cairo_t, decltype(&cairo_destroy)> holder(
      cairo_create(surface.get()), cairo_destroy);
  auto cr = holder.get();
  auto rgb = [&](int hex) {
    cairo_set_source_rgb(cr, ((hex >> 16) & 255) / 255.,
                         ((hex >> 8) & 255) / 255., (hex & 255) / 255.);
  };
  auto text = [&](double x, double y, string label, int size) {
    rgb(0x162d38);
    cairo_move_to(cr, x, y);
    cairo_set_font_size(cr, size);
    cairo_show_text(cr, label.c_str());
  };
  rgb(0xffffff);
  cairo_paint(cr);
  cairo_select_font_face(cr, "DejaVu Sans", CAIRO_FONT_SLANT_NORMAL,
                         CAIRO_FONT_WEIGHT_NORMAL);
  int row = 0;
  for (auto &[title, b] : views) {
    int col = 0;
    for (int scale : {6000, 50000, 500000}) {
      cairo_save(cr);
      cairo_translate(cr, width * col++, row * height);
      text(12, 23, title + "   1:" + std::to_string(scale) + "  visibility",
           16);
      cairo_rectangle(cr, 6, 34, width - 12, height - 40);
      cairo_clip(cr);
      rgb(0xf0f2f4);
      cairo_paint(cr);
      double coslat = cos((b[1] + b[3]) * .00872664626);
      double k = std::min((width - 20) / ((b[2] - b[0]) * coslat),
                          (height - 48) / (b[3] - b[1]));
      auto x = [&](double v) {
        return width * .5 + (v - (b[0] + b[2]) * .5) * k * coslat;
      };
      auto y = [&](double v) {
        return height * .5 + 15 - (v - (b[1] + b[3]) * .5) * k;
      };
      set<Cell> labels;
      auto tiles = catalog.query(b, false);
      for (int pass = 0; pass < 2; ++pass)
        for (auto &t : tiles) {
          osea::source::Query q;
          q.scale = scale;
          q.bounds = b;
          q.surfaces = !pass;
          q.features = pass;
          osea::source::read(t, q, [&](osea::Feature &&f) {
            auto draw = [&](auto &paths) {
              cairo_new_path(cr);
              for (auto &p : paths) {
                bool start = true;
                for (auto &v : p.points) {
                  double a = x(v.lonE7 / 1e7), z = y(v.latE7 / 1e7);
                  if (start)
                    cairo_move_to(cr, a, z);
                  else
                    cairo_line_to(cr, a, z);
                  start = false;
                }
              }
            };
            if (f.geometry.empty())
              return;
            if (!pass || f.type == "Building") {
              draw(f.geometry);
              rgb(f.type == "LandArea" ? 0xddd6a6 : pass ? 0x9c7651 : 0xb6e0f1);
              cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
              cairo_fill(cr);
            }
            draw(f.realEdges.empty() && pass &&
                         f.geometry.front().kind == osea::Path::line
                     ? f.geometry
                     : f.realEdges);
            rgb(pass ? 0x92518b : 0x576653);
            cairo_set_line_width(cr, .7);
            cairo_stroke(cr);
            if (!pass || !f.ownsSymbol || !f.anchor || f.type == "Building")
              return;
            double a = x(f.anchor->lonE7 / 1e7), z = y(f.anchor->latE7 / 1e7);
            if (a < 0 || a >= width || z < 30 || z >= height)
              return;
            rgb(0x124b5c);
            cairo_arc(cr, a, z, 1.6, 0, 6.284);
            cairo_fill(cr);
            auto name = str(f.source, "name");
            if (!name.empty() &&
                labels.insert({int(a / 105), int(z / 22)}).second)
              text(a + 3, z - 3, name, 11);
          });
        }
      cairo_restore(cr);
    }
    ++row;
  }
  text(10, row * height + 19,
       "© OpenStreetMap contributors • ODbL • OpenSeaMap • OpenCPN OSMSHP     "
       "|     Fixed views, changing display thresholds. Depths unknown. Not "
       "for navigation.",
       13);
  check(cairo_status(cr) == CAIRO_STATUS_SUCCESS &&
            cairo_surface_write_to_png(surface.get(), image.c_str()) ==
                CAIRO_STATUS_SUCCESS,
        "preview failed");
}
} // namespace
bool extra(const Names &a) {
  if (a[0] == "preview" && a.size() >= 3)
    preview(a[1], a[2], Names(a.begin() + 3, a.end()));
  else if (a[0] == "bindings" && a.size() == 2)
    std::cout << catalogue(a[1]) << "\n";
  else if (a[0] == "measure" && a.size() == 3)
    std::cout << measure(a[1], a[2]) << "\n";
  else
    return false;
  return true;
}
} // namespace chart
