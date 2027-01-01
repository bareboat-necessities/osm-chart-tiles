// Copyright (c) 2026 Mikhail Grushinskiy
#include "native.hpp"
#include <openssl/evp.h>
#include <zstd.h>
namespace chart {
namespace {
struct Context {
  GEOSContextHandle_t h = GEOS_init_r();
  string error;
  Context() {
    GEOSContext_setErrorMessageHandler_r(
        h, [](const char *s, void *p) { *static_cast<string *>(p) = s; },
        &error);
  }
  ~Context() { GEOS_finish_r(h); }
};
thread_local Context local;
string hex(const unsigned char *p) {
  string out;
  for (int i = 0; i < 32; i++) {
    out += "0123456789abcdef"[p[i] >> 4];
    out += "0123456789abcdef"[p[i] & 15];
  }
  return out;
}
} // namespace
GEOSContextHandle_t ctx() { return local.h; }
Geo take(GEOSGeometry *g) {
  if (!g)
    throw std::runtime_error("GEOS: " + local.error);
  return Geo(g);
}
Geo collect(vector<Geo> &&data, int kind) {
  vector<GEOSGeometry *> raw;
  raw.reserve(data.size());
  for (auto &g : data)
    raw.push_back(g.release());
  return take(GEOSGeom_createCollection_r(ctx(), kind, raw.data(), raw.size()));
}
Geo dissolve(vector<Geo> &&gs) {
  if (gs.empty())
    return take(GEOSGeom_createEmptyPolygon_r(ctx()));
  auto all = collect(std::move(gs));
  return take(GEOSUnaryUnionPrec_r(ctx(), all.get(), 1e-7));
}
// A precision overlay can collapse a narrow spit to a LineString alongside
// the remaining polygons. Only the disjoint areas belong in the next mask.
// Preserve all rings and their exact E7 vertices, including interior holes.
Geo surface(Geo g) {
  if (type(g.get()) == GEOS_POLYGON || type(g.get()) == GEOS_MULTIPOLYGON)
    return g;
  vector<Geo> polygons;
  each(g.get(), [&](Raw part) {
    if (type(part) == GEOS_POLYGON)
      polygons.push_back(clone(part));
  });
  return collect(std::move(polygons), GEOS_MULTIPOLYGON);
}
Geo polygonal(Raw g) {
  Geo fixed;
  if (!valid(g)) {
    fixed = take(GEOSMakeValid_r(ctx(), g));
    g = fixed.get();
  }
  if (type(g) == GEOS_POLYGON || type(g) == GEOS_MULTIPOLYGON) {
    if (GEOSGeom_getPrecision_r(ctx(), g) == 1e-7)
      return clone(g);
    return take(GEOSGeom_setPrecision_r(ctx(), g, 1e-7, 0));
  }
  vector<Geo> areas;
  each(g, [&](Raw p) {
    if (dim(p) == 2)
      areas.push_back(clone(p));
  });
  return dissolve(std::move(areas));
}
Geo line(const vector<XY> &pts, bool closed) {
  auto *seq = GEOSCoordSeq_copyFromBuffer_r(ctx(), pts.front().data(),
                                            pts.size(), 0, 0);
  return take(closed ? GEOSGeom_createLinearRing_r(ctx(), seq)
                     : GEOSGeom_createLineString_r(ctx(), seq));
}
Geo polygon(const vector<XY> &pts) {
  return take(
      GEOSGeom_createPolygon_r(ctx(), line(pts, true).release(), nullptr, 0));
}
XY anchor(Raw g) {
  auto p = dim(g) == 1 && type(g) != GEOS_GEOMETRYCOLLECTION
               ? take(GEOSInterpolateNormalized_r(ctx(), g, .5))
               : take(GEOSPointOnSurface_r(ctx(), g));
  XY xy;
  check(GEOSGeomGetX_r(ctx(), p.get(), &xy[0]) &&
            GEOSGeomGetY_r(ctx(), p.get(), &xy[1]),
        "anchor");
  return xy;
}
Bytes wkb(Raw g) {
  size_t size;
  auto *p = GEOSGeomToWKB_buf_r(ctx(), g, &size);
  check(p, "encode WKB");
  Bytes data(p, p + size);
  GEOSFree_r(ctx(), p);
  return data;
}
Geo fromWkb(const Bytes &bytes) {
  return take(GEOSGeomFromWKB_buf_r(ctx(), bytes.data(), bytes.size()));
}
string sha(const void *data, size_t size) {
  unsigned char md[32];
  check(EVP_Digest(data, size, md, nullptr, EVP_sha256(), nullptr), "SHA-256");
  return hex(md);
}
string digest(const File &file) {
  std::ifstream f(file, std::ios::binary);
  check(bool(f), "missing " + file.string());
  std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> h(EVP_MD_CTX_new(),
                                                            EVP_MD_CTX_free);
  check(EVP_DigestInit_ex(h.get(), EVP_sha256(), nullptr), "SHA init");
  Bytes buf(256 * 1024);
  while (f) {
    f.read((char *)buf.data(), buf.size());
    check(EVP_DigestUpdate(h.get(), buf.data(), f.gcount()), "SHA update");
  }
  unsigned char md[32];
  check(f.eof() && EVP_DigestFinal_ex(h.get(), md, nullptr), "SHA file");
  return hex(md);
}
Bytes compress(std::span<const uint8_t> data, int level) {
  thread_local std::unique_ptr<ZSTD_CCtx, decltype(&ZSTD_freeCCtx)> c(
      ZSTD_createCCtx(), ZSTD_freeCCtx);
  auto set = [&](ZSTD_cParameter key, int n) {
    check(!ZSTD_isError(ZSTD_CCtx_setParameter(c.get(), key, n)),
          "zstd parameter");
  };
  set(ZSTD_c_compressionLevel, level);
  set(ZSTD_c_checksumFlag, 1);
  set(ZSTD_c_windowLog, 23);
  Bytes out(ZSTD_compressBound(data.size()));
  size_t n =
      ZSTD_compress2(c.get(), out.data(), out.size(), data.data(), data.size());
  check(!ZSTD_isError(n), "compression");
  out.resize(n);
  return out;
}
} // namespace chart
