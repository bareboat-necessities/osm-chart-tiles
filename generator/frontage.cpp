#include "buildings.hpp"
#include "bands.hpp"
#include "dense_cities.inc"

namespace chart {
namespace {
// Count footprints over a 200 m square. Require stronger local evidence
// away from a listed city, including in towns absent from Natural Earth.
constexpr int bin = 40, radius = 2;
constexpr unsigned dense = 24, unlistedDense = 40;
constexpr double spacing = 2, reach = 80;
struct Point {
  double x, y;
  Point operator-(Point b) const { return {x - b.x, y - b.y}; }
  Point along(Point d, double t) const { return {x + d.x * t, y + d.y * t}; }
  double cross(Point b) const { return x * b.y - y * b.x; }
};
struct House {
  string id;
  size_t begin, end;
  double left, bottom, right, top;
  bool keep;
};
struct Bin {
  vector<unsigned> houses;
  unsigned centres = 0;
};

bool ordinary(const J &tags) {
  if (!tags.contains("building") || protectedBuilding(tags)) return false;
  // Only the stripped context records created by translate.cpp qualify.
  for (auto &[key, value] : tags.items())
    if (!one(key, {"building", "building:levels", "building:material", "height"}))
      return false;
  return !one(str(tags, "building"),
              {"lighthouse", "church", "cathedral", "chapel", "mosque",
               "synagogue", "temple", "castle", "fort", "tower", "boathouse",
               "transportation", "train_station", "port", "harbour"});
}
} // namespace

Selection selectDetail(const osea::Tile &tile, vector<Block> &blocks) {
  const auto &b = tile.bounds;
  const double dy = 111320, dx = dy * std::cos((b[1] + b[3]) * .00872664626);
  const double width = (b[2] - b[0]) * dx, height = (b[3] - b[1]) * dy;
  auto metres = [&](osea::Point p) {
    return Point{(p.lonE7 / 1e7 - b[0]) * dx, (p.latE7 / 1e7 - b[1]) * dy};
  };
  vector<House> houses;
  vector<Point> walls;
  vector<Point> smallCentres;
  Selection result;
  selectPassage(
      tile, 4, blocks,
      [&](const string &id, const string &kind, const J &tags, bool context,
          const vector<osea::Path> &paths) {
        if (str(tags, "leisure") == "marina" ||
            one(kind,
                {"Berth", "HarbourFacility", "FloatingDock", "DryDock"}) ||
            (kind == "DockArea" && (str(tags, "water") == "dock" ||
                                    str(tags, "waterway") == "dock")) ||
            one(str(tags, "man_made"), {"quay", "wharf"}) ||
            one(str(tags, "seamark:type"),
                {"berth", "harbour", "marina", "quay", "floating_dock"}))
          result.berthing = true;
        if (kind == "Road" && context && !hasFeatureName(tags) &&
            one(str(tags, "highway"),
                {"track", "service", "living_street", "residential",
                 "pedestrian", "unclassified"}) &&
            std::ranges::none_of(tags.items(), [](const auto &e) {
              return e.key().starts_with("seamark:") ||
                     e.key().starts_with("ref:") ||
                     one(e.key(), {"ref", "bridge", "tunnel", "ford", "port",
                                   "harbour", "access:boat", "ferry"});
            })) {
          result.omitted.insert(id);
        }
        if (kind != "Building" || paths.size() != 1 ||
            paths.front().kind != osea::Path::exterior)
          return;
        auto &ring = paths.front().points;
        House h{id,
                walls.size(),
                walls.size() + ring.size(),
                width,
                height,
                0,
                0,
                !context || !ordinary(tags)};
        for (auto p : ring) {
          auto v = metres(p);
          h.left = std::min(h.left, v.x);
          h.bottom = std::min(h.bottom, v.y);
          h.right = std::max(h.right, v.x);
          h.top = std::max(h.top, v.y);
          walls.push_back(v);
        }
        // No neighbour's real shoreline is available at this resolution.
        // Keep cut footprints and those a ray from the next tile could reach.
        h.keep |= h.left < reach || h.bottom < reach ||
                  h.right > width - reach || h.top > height - reach;
        // Tiny detached outbuildings are poor visual marks. Keep edge
        // fragments, landmarks and associated structures at every size.
        if (!h.keep && std::max(h.right - h.left, h.top - h.bottom) < 9) {
          // Count the footprint for density without letting its walls
          // obscure a retained building behind it.
          smallCentres.push_back({(h.left + h.right) / 2, (h.bottom + h.top) / 2});
          result.omitted.insert(id);
          walls.resize(h.begin);
          return;
        }
        houses.push_back(std::move(h));
      });
  if (houses.empty() || houses.size() + smallCentres.size() < dense)
    return result;

  const int cols = int(width / bin) + 1, rows = int(height / bin) + 1;
  vector<Bin> grid(size_t(cols) * rows);
  auto at = [&](int x, int y) -> Bin & { return grid.at(y * cols + x); };
  auto column = [&](double x) { return std::clamp(int(x / bin), 0, cols - 1); };
  auto row = [&](double y) { return std::clamp(int(y / bin), 0, rows - 1); };
  for (auto p : smallCentres)
    ++at(column(p.x), row(p.y)).centres;
  for (unsigned i = 0; i < houses.size(); ++i) {
    auto &h = houses[i];
    int cx = column((h.left + h.right) / 2), cy = row((h.bottom + h.top) / 2);
    ++at(cx, cy).centres;
    for (int y = row(h.bottom); y <= row(h.top); ++y)
      for (int x = column(h.left); x <= column(h.right); ++x)
        at(x, y).houses.push_back(i);
  }
  struct Centre {
    Point p;
    double radiusSquared;
  };
  vector<Centre> nearby;
  for (auto &city : denseCities) {
    Point p{(city.lon - b[0]) * dx, (city.lat - b[1]) * dy};
    double r = 1000. * city.radiusKm;
    if (p.x >= -r && p.x < width + r && p.y >= -r && p.y < height + r)
      nearby.push_back({p, r * r});
  }
  bool urban = false;
  for (auto &h : houses) {
    if (h.keep) continue;
    int cx = column((h.left + h.right) / 2), cy = row((h.bottom + h.top) / 2);
    unsigned count = 0;
    for (int y = std::max(0, cy - radius); y <= std::min(rows - 1, cy + radius); ++y)
      for (int x = std::max(0, cx - radius); x <= std::min(cols - 1, cx + radius); ++x)
        count += at(x, y).centres;
    Point centre{(h.left + h.right) / 2, (h.bottom + h.top) / 2};
    bool listed = std::ranges::any_of(nearby, [&](const Centre &city) {
      auto d = centre - city.p;
      return d.x * d.x + d.y * d.y <= city.radiusSquared;
    });
    h.keep = count < (listed ? dense : unlistedDense);
    urban |= !h.keep;
  }
  if (!urban)
    return result;

  // Use only genuine coast segments of the corrected Full surface.
  // Artificial edges of clipped land polygons must never count as banks.
  vector<osea::Path> banks;
  osea::source::Query full;
  full.level = osea::bands.back().surface;
  full.features = false;
  osea::source::read(tile, full, [&](osea::Feature &&f) {
    if (!f.realEdges.empty()) banks = std::move(f.realEdges);
  });
  if (banks.empty())
    return result;

  // A cross-section intersects walls at p + t*d = a + u*(z-a).
  // The closest wall on EACH side wins. Ring direction is immaterial.
  auto cast = [&](Point p, Point d) {
    double nearest = reach;
    House *front = nullptr;
    const auto q = p.along(d, reach);
    for (int y = row(std::min(p.y, q.y)); y <= row(std::max(p.y, q.y)); ++y)
      for (int x = column(std::min(p.x, q.x)); x <= column(std::max(p.x, q.x)); ++x)
        for (auto i : at(x, y).houses) {
          auto &h = houses[i];
          const auto end = p.along(d, nearest);
          if (std::min(p.x, end.x) > h.right || std::max(p.x, end.x) < h.left ||
              std::min(p.y, end.y) > h.top || std::max(p.y, end.y) < h.bottom)
            continue;
          for (auto j = h.begin + 1; j < h.end; ++j) {
            const Point a = walls[j - 1], edge = walls[j] - a;
            double det = d.cross(edge);
            if (det == 0) continue;
            double t = (a - p).cross(edge) / det;
            if (t < 0 || t >= nearest) continue;
            double u = (a - p).cross(d) / det;
            if (u < 0 || u > 1) continue;
            nearest = t;
            front = &h;
          }
        }
    if (front) front->keep = true;
  };
  for (auto &path : banks)
    for (size_t i = 1; i < path.points.size(); ++i) {
      Point a = metres(path.points[i - 1]), d = metres(path.points[i]) - a;
      const double length = std::hypot(d.x, d.y);
      int n = int(std::ceil(length / spacing));
      for (int k = 0; k < n; ++k) {
        auto p = a.along(d, (k + .5) / n);
        cast(p, {-d.y / length, d.x / length});
        cast(p, {d.y / length, -d.x / length});
      }
    }
  for (auto &h : houses)
    if (!h.keep)
      result.omitted.insert(std::move(h.id));
  return result;
}
} // namespace chart
