// Copyright (c) 2026 Mikhail Grushinskiy
#pragma once
#include <osea/reader.hpp>
#include <map>
#include <osea/vocabulary.hpp>

// Two indexes accompany the charts. Each file covers one 15-degree square and
// is listed in the catalog. Load the squares you need, in any order.
namespace osea {
struct Place {
  std::vector<std::string> names; // local name first, then its alternatives
  std::string type;               // class spelling, such as LandRegion
  vocabulary::Class classCode{};
  std::string object;             // OSM object such as n123, or empty
  Point position;
  unsigned scale{};               // smallest display denominator that shows it
};
// Find charted objects by name without opening any chart.
class NameIndex {
public:
  // Reads one names file. Throws without changing the index if it is invalid
  // or differs from the digest that the catalog lists for it.
  void add(const std::filesystem::path &, std::string_view sha256 = {});
  // Every word has to begin a word of the same name. Case, accents and
  // punctuation do not matter. The best matches come first, and near breaks
  // ties by distance.
  std::vector<const Place *> search(std::string_view text, size_t limit = 20,
                                    std::optional<Point> near = {}) const;
  const std::vector<Place> &places() const { return places_; }
private:
  std::vector<Place> places_;
  std::vector<std::vector<std::string>> folded_;
};
// Lower case Latin, Greek and Cyrillic letters without accents.
std::string foldName(std::string_view);

// Metres. Leave a size at zero when it does not restrict the route.
struct Vessel {
  double draught{}, beam{}, height{}, length{};
};
struct Leg {
  std::string name, type;
  double metres{};
};
struct Route {
  std::vector<Point> points;
  std::vector<Leg> legs;
  double metres{};
  unsigned locks{};
  // Parts of the way where at least one size of the vessel could not be
  // checked, because OpenStreetMap has no limit for it.
  double unverifiedMetres{};
};
// Rivers, canals and marked tracks joined into one network.
class WaterwayGraph {
public:
  struct Traits {
    std::string name, type;
    bool lock{}, closed{};
    // Centimetres, zero when unknown: draught, beam, height and length.
    std::array<uint32_t, 4> limits{};
  };
  // Reads one waterways file under the same conditions.
  void add(const std::filesystem::path &, std::string_view sha256 = {});
  // The shortest way the vessel can take. Empty when either end is further
  // than reach metres from the network, or when no way connects them.
  std::optional<Route> route(Point from, Point to, const Vessel & = {},
                             double reach = 2000) const;
  size_t nodes() const { return nodes_.size(); }
  size_t edges() const { return edges_.size(); }
private:
  struct Edge {
    uint32_t from{}, to{}, traits{};
    std::vector<Point> points; // both ends included
    double metres{};
  };
  struct Spot {
    size_t edge{}, segment{};
    Point point;
    double along{}, distance{};
  };
  bool passes(const Edge &, const Vessel &) const;
  std::optional<Spot> nearest(Point, const Vessel &, double reach) const;
  std::vector<Point> nodes_;
  std::vector<Edge> edges_;
  std::vector<Traits> traits_;
  std::vector<std::vector<uint32_t>> links_;
  // Loose ends on the rim of a square wait here for their neighbour.
  std::map<std::pair<int32_t, int32_t>, uint32_t> rim_;
};
} // namespace osea
