// Generate a tiny synthetic land sheet through the same GDAL driver as OSMSHP.
#include <gdal.h>
#include <ogr_api.h>
#include <stdexcept>
#include <string>
int main(int argc, char **argv) {
  if (argc != 6)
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
  OGR_G_AddPoint_2D(ring, e, n);
  OGR_G_AddPoint_2D(ring, e, s);
  OGR_G_AddPoint_2D(ring, w, s);
  if (OGR_G_AddGeometryDirectly(polygon, ring) != OGRERR_NONE)
    return 4;
  auto f = OGR_F_Create(OGR_L_GetLayerDefn(layer));
  if (OGR_F_SetGeometryDirectly(f, polygon) != OGRERR_NONE)
    return 5;
  auto err = OGR_L_CreateFeature(layer, f);
  OGR_F_Destroy(f);
  GDALClose(dataset);
  return err != OGRERR_NONE;
}
