// Copyright (c) 2026 Mikhail Grushinskiy
#include "geography.hpp"
#include "pipeline.hpp"
#include <gdal.h>
#include <ogr_api.h>

namespace chart {
namespace {
using Dataset = std::unique_ptr<void, decltype(&GDALClose)>;
string field(OGRFeatureH f, const char *name) {
  int i = OGR_F_GetFieldIndex(f, name);
  return i < 0 ? string() : string(OGR_F_GetFieldAsString(f, i));
}
int number(OGRFeatureH f, const char *name) {
  int i = OGR_F_GetFieldIndex(f, name);
  return i < 0 ? 0 : OGR_F_GetFieldAsInteger(f, i);
}
Geo point(XY xy) {
  return take(GEOSGeom_createPointFromXY_r(ctx(), xy[0], xy[1]));
}
Geo geometry(OGRGeometryH g) {
  Bytes bytes(OGR_G_WkbSize(g));
  check(OGR_G_ExportToWkb(g, wkbNDR, bytes.data()) == OGRERR_NONE,
        "reference geometry");
  return fromWkb(bytes);
}
void reference(Geography &out, const string &layer, OGRFeatureH f, const Box &envelope) {
  auto shape = OGR_F_GetGeometryRef(f);
  if (!shape || OGR_G_IsEmpty(shape))
    return;
  auto name = field(f, "name_en");
  if (name.empty())
    name = field(f, "name");
  auto feature = field(f, "featurecla");
  auto rank = number(f, "scalerank");
  if (layer != "borders" && name.empty())
    return;
  Reference r;
  auto &o = r.object;
  auto &c = r.component;
  o.key = "ne/" + layer + "/" + field(f, "ne_id");
  o.origin = J::array();
  o.tags = {{"source", "Natural Earth"}, {"featurecla", feature}};
  auto wikidata = field(f, "wikidataid");
  if (!wikidata.empty())
    o.tags["wikidata"] = wikidata;
  c.kind = "LandRegion";
  if (layer == "borders") {
    // Preserve the actual boundary status. These lines never close on
    // a chart edge and never supply land polygons or maritime limits.
    o.geometry = geometry(shape);
    o.tags["boundary"] = "administrative";
    o.tags["admin_level"] = "2";
    c.kind = "AdministrationArea";
    c.scale = 50000000;
  } else if (layer == "countries") {
    o.tags["place"] = "country";
    o.geometry =
        point({std::stod(field(f, "label_x")), std::stod(field(f, "label_y"))});
    c.scale = number(f, "labelrank") <= 4 ? 50000000 : 8000000;
  } else if (layer == "cities") {
    bool capital = number(f, "adm0cap") == 1 || feature == "Admin-0 capital";
    auto pop = number(f, "pop_max");
    if (!capital && pop < 200000)
      return;
    o.tags["place"] = "city";
    if (capital)
      o.tags["capital"] = "yes";
    c.scale = capital ? 50000000 : pop >= 1000000 ? 6000000 : 2000000;
  } else if (layer == "peaks") {
    int height = number(f, "elevation");
    if (!one(feature, {"mountain", "volcano"}) || height < 800)
      return;
    c.kind = "LandElevation";
    o.tags["natural"] = feature == "volcano" ? "volcano" : "peak";
    o.tags["ele"] = std::to_string(height);
    c.attrs["elevation"] = height;
    c.scale = height >= 4000 || rank <= 4 ? 30000000
              : height >= 2000            ? 6000000
                                          : 2000000;
  } else if (layer == "seas") {
    c.kind = "SeaAreaNamedWaterArea";
    o.tags["natural"] = feature;
    c.scale = rank <= 2 ? 50000000 : rank <= 4 ? 10000000 : 2000000;
  } else if (layer == "lakes") {
    if (rank > 6)
      return;
    c.kind = "Lake";
    o.tags["water"] = "lake";
    c.scale = rank <= 2 ? 20000000 : rank <= 4 ? 5000000 : 2000000;
  } else if (layer == "regions") {
    if (feature == "Continent" || rank > 7)
      return;
    c.scale = rank <= 2 ? 12000000 : rank <= 4 ? 5000000 : 2000000;
  } else {
    throw std::runtime_error("unrecognized reference layer " + layer);
  }
  if (!o.geometry) {
    auto g = geometry(shape);
    // The extents of named seas, ranges and lakes are only label guides.
    // In particular, do not paint an alternate shore from this dataset.
    if (one(feature, {"ocean", "sea"}) && !owns(envelope, anchor(g.get()))) {
      g = clip(g.get(), rect(envelope).get());
      if (empty(g.get()) || dim(g.get()) != 2)
        return;
    }
    o.geometry = point(anchor(g.get()));
  }
  o.box = extent(o.geometry.get());
  o.xy = anchor(o.geometry.get());
  if (layer != "borders") {
    if (!owns(envelope, o.xy))
      return;
    o.tags["name"] = name;
    c.attrs["featureName"] =
        J::array({{{"name", name},
                   {"nameUsage", 1},
                   {"language", field(f, "name_en").empty() ? "und" : "eng"}}});
  }
  c.attrs["scaleMinimum"] = c.scale;
  r.label = dim(o.geometry.get()) == 0;
  r.shape = wkb(o.geometry.get());
  o.geometry.reset();
  out.push_back(std::move(r));
}
} // namespace

Geography loadGeography(const File &cache, J &catalog) {
  GDALAllRegister();
  const auto envelope = chartBounds();
  Geography out;
  auto spec = cfg("geography");
  for (auto &[layer, source] : spec.items()) {
    auto path = cache / "geography" / File(str(source, "url")).filename();
    check(digest(path) == str(source, "sha256"),
          "unverified geography " + layer);
    string zip = "/vsizip/" + fs::absolute(path).string();
    Dataset ds(
        GDALOpenEx(zip.c_str(), GDAL_OF_VECTOR, nullptr, nullptr, nullptr),
        GDALClose);
    check(ds && GDALDatasetGetLayerCount(ds.get()) == 1,
          "open geography " + layer);
    auto data = GDALDatasetGetLayer(ds.get(), 0);
    OGR_L_SetSpatialFilterRect(data, envelope[0], envelope[1], envelope[2],
                               envelope[3]);
    auto start = out.size();
    set<string> labels;
    while (auto f = OGR_L_GetNextFeature(data)) {
      std::unique_ptr<void, decltype(&OGR_F_Destroy)> holder(f, OGR_F_Destroy);
      auto before = out.size();
      reference(out, layer, f, envelope);
      // The Great Barrier Reef has two source polygons with the same
      // Natural Earth ID. Emit one label and keep all non-label geometry.
      if (out.size() > before && out.back().label &&
          !labels.insert(out.back().object.key).second)
        out.pop_back();
    }
    check(out.size() > start, "empty geography " + layer);
    source["records"] = out.size() - start;
  }
  catalog["geography"] = std::move(spec);
  catalog["attribution"] = str(catalog, "attribution") + " • Natural Earth";
  return out;
}
} // namespace chart
