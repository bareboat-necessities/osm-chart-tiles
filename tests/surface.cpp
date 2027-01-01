// Copyright (c) 2026 Mikhail Grushinskiy
// Generate a tiny synthetic land sheet through the same GDAL driver as OSMSHP.
#include <gdal.h>
#include <ogr_api.h>
#include <stdexcept>
#include <string>
int main(int argc, char **argv) {
  if (argc != 6 && argc != 7)
    return 1;
  GDALAllRegister();
  auto driver = GDALGetDriverByName("ESRI Shapefile");
  auto dataset = GDALCreate(driver, argv[1], 0, 0, 0, GDT_Unknown, nullptr);
  if (!dataset)
    return 2;
  auto layer =
      GDALDatasetCreateLayer(dataset, "land", nullptr, wkbPolygon, nullptr);
  if (!layer)
    return 3;
  auto polygon = OGR_G_CreateGeometry(wkbPolygon);
  auto ring = OGR_G_CreateGeometry(wkbLinearRing);
  double w = std::stod(argv[2]), s = std::stod(argv[3]), e = std::stod(argv[4]),
         n = std::stod(argv[5]);
  OGR_G_AddPoint_2D(ring, w, s);
  OGR_G_AddPoint_2D(ring, w, n);
  if (argc == 7 && std::string(argv[6]) == "spit") {
    // Precision noding of the lake edge collapses the narrow tip to a line.
    OGR_G_AddPoint_2D(ring, w + .0000100, s + .0000002);
    OGR_G_AddPoint_2D(ring, e, s + .0000023);
  } else {
    OGR_G_AddPoint_2D(ring, e, n);
  }
  OGR_G_AddPoint_2D(ring, e, s);
  OGR_G_AddPoint_2D(ring, w, s);
  if (OGR_G_AddGeometryDirectly(polygon, ring) != OGRERR_NONE)
    return 4;
  if (argc == 7 && std::string(argv[6]) == "pond") {
    auto hole = OGR_G_CreateGeometry(wkbLinearRing);
    OGR_G_AddPoint_2D(hole, .2, .1);
    OGR_G_AddPoint_2D(hole, .201, .1);
    OGR_G_AddPoint_2D(hole, .201, .101);
    OGR_G_AddPoint_2D(hole, .2, .101);
    OGR_G_AddPoint_2D(hole, .2, .1);
    if (OGR_G_AddGeometryDirectly(polygon, hole) != OGRERR_NONE)
      return 4;
  }
  auto f = OGR_F_Create(OGR_L_GetLayerDefn(layer));
  if (OGR_F_SetGeometryDirectly(f, polygon) != OGRERR_NONE)
    return 5;
  auto err = OGR_L_CreateFeature(layer, f);
  OGR_F_Destroy(f);
  GDALClose(dataset);
  return err != OGRERR_NONE;
}
