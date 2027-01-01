// Copyright (c) 2026 Mikhail Grushinskiy
#include "buildings.hpp"
#include "native.hpp"
#include <charconv>
#include <cstring>
#include <format>
#include <numeric>
#include <regex>

namespace chart {
J policy, bindings;
namespace {
bool enabled(const J &t, const string &key) {
  return t.contains(key) && !one(str(t, key), {"no", "false", "0", ""});
}
const string &first(const J &t, std::initializer_list<string> keys) {
  for (auto &k : keys)
    if (!str(t, k).empty())
      return str(t, k);
  static string empty;
  return empty;
}
vector<string> split(const string &s) {
  vector<string> out;
  for (size_t start = 0; start < s.size();) {
    auto pos = s.find(';', start);
    out.push_back(s.substr(start, pos - start));
    if (pos == string::npos)
      break;
    start = pos + 1;
  }
  return out;
}
std::optional<double> number(const string &s) {
  if (s.empty() || !std::isdigit((unsigned char)s.front()) ||
      !std::isdigit((unsigned char)s.back()))
    return {};
  double d;
  auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), d,
                                      std::chars_format::fixed);
  if (error != std::errc() || end != s.data() + s.size() || d >= 1e6)
    return {};
  return d;
}
bool prefix(const J &t, const string &k);
J codes(const string &s, const J &dict);
// A depth in metres, with or without its unit. Other units stay unmapped.
std::optional<double> metres(string s) {
  for (std::string_view unit : {" m", "m"})
    if (s.ends_with(unit)) {
      s.resize(s.size() - unit.size());
      break;
    }
  return number(s);
}
// VHF channels in the order of the tag.
J channels(const J &t) {
  J out = J::array();
  auto &type = str(t, "seamark:type");
  for (auto &item : split(first(t, {"vhf", "vhf_channel", "vhf:channel",
                                    "seamark:" + type + ":channel",
                                    "seamark:radio_station:channel"}))) {
    auto a = item.find_first_not_of(' ');
    if (a != string::npos)
      out.push_back(item.substr(a, item.find_last_not_of(' ') - a + 1));
  }
  return out;
}
// A tagged limit in metres. Zero and nonsense are not limits.
std::optional<double> limit(const J &t, std::initializer_list<string> keys) {
  if (auto n = metres(first(t, keys)); n && *n > 0 && *n < 1000)
    return n;
  return {};
}
bool prefix(const J &t, const string &k) {
  auto &m = t.get_ref<const J::object_t &>();
  auto p = m.lower_bound(k);
  return p != m.end() && p->first.starts_with(k);
}
bool boat(const J &t) {
  return enabled(t, "boat") || enabled(t, "motorboat") ||
         enabled(t, "navigable");
}
bool fuel(const J &t) {
  bool marine = str(t, "waterway") == "fuel" || enabled(t, "fuel:marine") ||
                enabled(t, "boat:fuel") || enabled(t, "harbour:fuel");
  bool dock = one(str(t, "man_made"), {"pier", "quay", "pontoon", "jetty"}) ||
              one(str(t, "waterway"), {"dock", "berth"}) ||
              str(t, "leisure") == "marina" || enabled(t, "mooring");
  return marine ||
         (str(t, "boat") != "no" &&
          ((str(t, "amenity") == "fuel" && boat(t)) ||
           (dock && (str(t, "amenity") == "fuel" || enabled(t, "fuel:diesel") ||
                     enabled(t, "fuel:octane_95")))));
}
bool moving(const J &t) {
  return enabled(t, "bridge:movable") ||
         one(str(t, "bridge"), {"movable", "swing", "bascule", "lift",
                                "drawbridge", "retractable", "submersible"});
}
bool named(const J &t) {
  return !first(t, {"name", "seamark:name", "name:en", "bridge:name",
                    "lock_name", "loc_name", "int_name", "official_name",
                    "short_name", "alt_name"})
              .empty() ||
         prefix(t, "name:");
}
std::optional<double> elevation(const J &t) {
  auto s = first(t, {"ele", "seamark:land_elevation:elevation"});
  if (s.ends_with(" m"))
    s.resize(s.size() - 2);
  bool negative = s.starts_with("-");
  auto value = number((negative || s.starts_with("+")) ? s.substr(1) : s);
  if (value && negative)
    *value = -*value;
  return value;
}
bool church(const J &t) {
  return one(str(t, "building"),
             {"church", "chapel", "cathedral", "basilica"}) ||
         (str(t, "amenity") == "place_of_worship" &&
          str(t, "religion") == "christian") ||
         one(str(t, "historic"), {"church", "chapel", "cathedral"});
}
bool cave(const J &t) {
  return one(str(t, "natural"),
             {"cave_entrance", "cave", "sea_cave", "grotto", "grotte"}) ||
         one(str(t, "cave"), {"yes", "entrance", "sea_cave", "grotto"}) ||
         enabled(t, "cave:entrance") || enabled(t, "grotto");
}
bool beach(const J &t) {
  return str(t, "natural") == "beach" || str(t, "leisure") == "beach" ||
         enabled(t, "beach");
}
bool reserve(const J &t) {
  auto &b = str(t, "boundary");
  return one(b, {"marine_protected_area", "protected_area", "national_park",
                 "nature_reserve", "national_reserve"}) ||
         one(str(t, "leisure"), {"nature_reserve", "national_park"}) ||
         enabled(t, "protected_area") || t.contains("protect_class") ||
         t.contains("protection_title");
}
const string &bottom(const J &t) {
  return first(t, {"seamark:seabed_area:surface", "seamark:seabed:surface",
                   "seamark:anchorage:surface", "seamark:mooring_area:surface",
                   "seamark:seabed_area:nature", "seabed:surface", "seabed",
                   "waterway:bottom", "bottom"});
}
bool mark(const string &k) {
  return k.ends_with("Buoy") || k.ends_with("Beacon");
}
bool lit(const J &t) {
  return prefix(t, "seamark:light:") || enabled(t, "seamark:light");
}
// What a harbour or a quay with moorings offers, as S-101 facility codes.
set<int> harbourServices(const J &t) {
  bool harbour = str(t, "leisure") == "marina" || enabled(t, "harbour") ||
                 enabled(t, "harbor") || str(t, "waterway") == "boatyard" ||
                 one(str(t, "seamark:type"), {"harbour", "small_craft_facility"});
  bool quay = enabled(t, "mooring") &&
              one(str(t, "man_made"), {"pier", "quay", "pontoon", "jetty"});
  set<int> out;
  if (!harbour && !quay)
    return out;
  static const vector<pair<int, vector<string>>> services = {
      {3, {"boat_lift", "travel_lift"}},
      {7, {"restaurant"}},
      {12, {"drinking_water", "water_supply", "water_point"}},
      {14, {"power_supply", "electricity", "shore_power"}},
      {16, {"shower", "showers"}},
      {17, {"laundry", "washing_machine"}},
      {18, {"toilets"}},
      {21, {"waste_disposal", "waste_basket"}},
      {26, {"sanitary_dump_station", "pump_out"}},
      {28, {"slipway"}},
      {32, {"boat:repair"}}};
  for (auto &[code, keys] : services)
    for (auto &key : keys)
      if (enabled(t, key))
        out.insert(code);
  for (auto key : {"capacity:visitors", "capacity:guests", "capacity:visitor"})
    if (number(str(t, key)).value_or(0) > 0)
      out.insert(1);
  if (one(str(t, "mooring"), {"visitor", "visitors", "guest", "guests", "transient"}) ||
      enabled(t, "mooring:visitor"))
    out.insert(1);
  return out;
}
// Distinct colours of every light on the object, in tag order.
vector<string> lightColours(const J &t) {
  vector<string> out;
  for (auto &[k, v] : t.items())
    if (k.starts_with("seamark:light:") && k.ends_with(":colour"))
      for (auto &c : split(v.get_ref<const string &>()))
        if (std::ranges::find(out, c) == out.end())
          out.push_back(c);
  return out;
}
// Light fields by OpenSeaMap group. Group "0" holds the unnumbered fields,
// which every numbered light inherits.
map<string, J> lightGroups(const J &t) {
  map<string, J> groups;
  for (auto &[k, v] : t.items())
    if (k.starts_with("seamark:light:")) {
      auto field = k.substr(14);
      auto colon = field.find(':');
      string id = "0";
      if (colon != string::npos) {
        if (!colon || field.find_first_not_of("0123456789") != colon)
          continue;
        id = field.substr(0, colon);
        field.erase(0, colon + 1);
      }
      groups[id][field] = v;
    }
  return groups;
}
// A field of the first light in numeric order, falling back to the
// unnumbered fields.
string lightValue(const J &t, const string &field) {
  auto groups = lightGroups(t);
  const J *light = nullptr;
  string id;
  for (auto &[k, g] : groups)
    if (k != "0" && (!light || k.size() < id.size() ||
                     (k.size() == id.size() && k < id))) {
      light = &g;
      id = k;
    }
  if (light && light->contains(field))
    return str(*light, field);
  return groups.contains("0") ? str(groups.at("0"), field) : "";
}
// The system of a buoy or beacon class: Cardinal for CardinalBuoy and
// CardinalBeacon.
string markFamily(const string &kind) {
  for (string form : {"Buoy", "Beacon"})
    if (kind.ends_with(form))
      return kind.substr(0, kind.size() - form.size());
  return "";
}
// The mark class of an OpenSeaMap attribute group. A group typed with the
// wrong system takes the class its own category or colours state: a
// special purpose beacon in the east category is a cardinal beacon, and a
// black-red-black cardinal buoy without a cardinal category marks an
// isolated danger.
string markClass(const J &t, const string &group) {
  auto &marks = policy.at("marks");
  if (!marks.contains(group))
    return "";
  string kind = marks.at(group), family = markFamily(kind);
  if (family.empty())
    return kind;
  string form = kind.substr(family.size());
  if (!one(family, {"Lateral", "Cardinal", "SpecialPurposeGeneral",
                    "IsolatedDanger", "SafeWater"}))
    return kind;
  string key = "seamark:" + group + ":";
  auto &category = str(t, key + "category");
  if (one(category, {"north", "east", "south", "west"}))
    return "Cardinal" + form;
  if (one(category, {"port", "starboard", "preferred_channel_port",
                     "preferred_channel_starboard"}))
    return "Lateral" + form;
  if (family == "Cardinal" &&
      (split(str(t, key + "colour")) ==
           vector<string>{"black", "red", "black"} ||
       str(t, "seamark:topmark:shape") == "2 spheres"))
    return "IsolatedDanger" + form;
  return kind;
}
} // namespace
// Imported lights describe the tower they stand on as a special purpose
// beacon group holding only its colour, shape, construction or height.
// Such a group states no purpose and carries no topmark.
bool towerGroup(const J &t) {
  return one(str(t, "seamark:type"), {"", "light", "light_minor", "light_major"}) &&
         prefix(t, "seamark:beacon_special_purpose:") &&
         !t.contains("seamark:beacon_special_purpose:category") &&
         !prefix(t, "seamark:topmark:");
}
// A light whose name, or the article it links to, calls it a lighthouse
// stands on one. Buoys and beacons keep their own type whatever their name
// says.
std::optional<double> tagMetres(const string &s) { return metres(s); }
bool lighthouse(const J &t) {
  auto &type = str(t, "seamark:type");
  if (str(t, "man_made") == "lighthouse" ||
      str(t, "building") == "lighthouse" ||
      str(t, "historic") == "lighthouse" || type == "lighthouse" ||
      str(t, "seamark:landmark:category") == "lighthouse")
    return true;
  if (!lit(t) && !one(type, {"light", "light_minor", "light_major"}))
    return false;
  if (!one(type, {"", "light", "light_minor", "light_major"}))
    return false;
  bool tower = towerGroup(t);
  for (auto &[k, v] : t.items())
    if (k.starts_with("seamark:buoy_") ||
        (k.starts_with("seamark:beacon_") &&
         !(tower && k.starts_with("seamark:beacon_special_purpose:"))) ||
        k.starts_with("seamark:light_float:") ||
        k.starts_with("seamark:light_vessel:") ||
        k.starts_with("seamark:mooring:"))
      return false;
  for (auto key : {"name", "seamark:name", "name:en", "official_name",
                   "alt_name", "wikipedia"}) {
    string name = str(t, key);
    std::ranges::transform(name, name.begin(), [](unsigned char c) {
      return static_cast<char>(std::tolower(c));
    });
    for (auto &word : policy.at("landmark").at("lighthouseNames"))
      if (name.find(word.get<string>()) != string::npos)
        return true;
  }
  return false;
}
// A lighthouse, or a landmark that states it supports a light.
bool supportsLight(const J &t) {
  if (lighthouse(t))
    return true;
  auto functions = split(str(t, "seamark:landmark:function"));
  return std::ranges::find(functions, "light_support") != functions.end();
}
// Whether the lights of t add anything to those of a second mapping on the
// same tower. A bare light type or a copy does not. Under one list of lights
// number the same light can be worded differently, but not hold more sectors.
bool ownLight(const J &t, const J &other) {
  const string prefix = "seamark:light:";
  bool copy = true, sectors = false;
  for (auto &[k, v] : t.items()) {
    if (!k.starts_with(prefix))
      continue;
    copy &= other.contains(k) && other.at(k) == v;
    auto group = k.substr(0, k.find(':', prefix.size()) + 1);
    if (std::isdigit(static_cast<unsigned char>(k[prefix.size()])))
      sectors |= std::ranges::none_of(other.items(), [&](auto &e) {
        return e.key().starts_with(group);
      });
  }
  if (copy)
    return false;
  auto &reference = str(t, "seamark:light:reference");
  return sectors || reference.empty() ||
         reference != str(other, "seamark:light:reference");
}
// An object holding only a light and the equipment fitted with it.
bool bareLight(const Object &o) {
  bool light = false;
  for (auto &r : o.roles) {
    if (!one(r.kind, {"light", "RadarReflector", "RadarTransponderBeacon",
                      "FogSignal", "PhysicalAISAidToNavigation"}))
      return false;
    light |= r.kind == "light";
  }
  return light;
}
// An explicit system tag wins. Otherwise the position decides between IALA
// regions A and B. Region B swaps the lateral colours red and green.
bool regionB(const J &t, XY p) {
  for (auto &[k, v] : t.items())
    if (k.starts_with("seamark:") && k.ends_with(":system")) {
      if (v == "iala-b")
        return true;
      if (v == "iala-a")
        return false;
    }
  for (auto &b : policy.at("aids").at("regionB"))
    if (p[0] >= b[0].get<double>() && p[0] < b[2].get<double>() &&
        p[1] >= b[1].get<double>() && p[1] < b[3].get<double>())
      return true;
  return false;
}
// Physical objects that can carry a light. A light beside one of them is
// fixed to it even when OSM keeps the two apart.
bool structure(const string &k) {
  return mark(k) ||
         one(k, {"Landmark", "LightFloat", "LightVessel", "OffshorePlatform",
                 "Pile", "Dolphin", "Bollard", "Bridge", "PylonBridgeSupport",
                 "ShorelineConstruction", "Pontoon", "Building", "FloatingDock",
                 "DryDock", "Hulk", "Crane", "WindTurbine", "SiloTank",
                 "FortifiedStructure", "Dam", "Gate", "Berth", "Daymark",
                 "Wreck", "Obstruction", "UnderwaterAwashRock", "LandArea",
                 "osea:Mooring", "osea:CoastalRock"});
}
// A light standing alone on a node can only be lateral when every light on
// it shows the same single lateral colour. Fixed-structure equipment such as
// sectors, leading or directional lights and daymarks keeps the light alone.
bool loneLateralLight(const Object &o) {
  auto &t = o.tags;
  if (!o.key.starts_with("n") ||
      !one(str(t, "seamark:type"), {"", "light", "light_minor"}) ||
      t.contains("man_made") || t.contains("building") || t.contains("bridge") ||
      !bareLight(o))
    return false;
  auto groups = lightGroups(t);
  if (std::ranges::count_if(groups, [](auto &g) { return g.first != "0"; }) > 1)
    return false;
  for (auto &[k, v] : t.items())
    if (k.starts_with("seamark:light:") &&
        (k.ends_with(":category") || k.ends_with(":orientation") ||
         k.ends_with(":sector_start") || k.ends_with(":sector_end")))
      return false;
  auto colours = lightColours(t);
  return colours.size() == 1 && one(colours[0], {"red", "green"});
}
bool hasFeatureName(const J &tags) { return named(tags); }
int roadClass(std::string_view h) {
  if (h == "motorway" || h == "motorway_link")
    return 1;
  if (h == "trunk" || h == "trunk_link" || h == "primary" ||
      h == "primary_link" || h == "secondary" || h == "secondary_link")
    return 2;
  if (h == "tertiary" || h == "tertiary_link" || h == "unclassified" ||
      h == "service" || h == "road")
    return 3;
  if (h == "track" || h == "pedestrian")
    return 4;
  if (h == "residential" || h == "living_street")
    return 6;
  return 0;
}
bool island(const J &t) {
  return one(str(t, "place"), {"island", "islet"}) ||
         one(str(t, "natural"), {"island", "islet"}) ||
         one(str(t, "landform"), {"island", "islet"});
}
bool water(const J &t) {
  return str(t, "area") != "no" &&
         (str(t, "natural") == "water" ||
          one(str(t, "waterway"), {"riverbank", "dock", "canal", "river",
                                   "tidal_channel", "basin"}) ||
          one(str(t, "landuse"), {"reservoir", "basin"}) ||
          one(str(t, "water"),
              {"river", "reservoir", "lake", "lagoon", "dock", "canal", "basin",
               "tidal_channel", "lock", "channel"}));
}
// The S-101 class of a limit at sea, or empty. OSM maps these limits as lines
// tagged maritime=yes, or boundary=maritime, and border_type names the zone.
string maritimeLimit(const J &t) {
  auto &boundary = str(t, "boundary");
  bool marked = enabled(t, "maritime");
  string kind = str(t, "border_type");
  std::ranges::transform(kind, kind.begin(), [](unsigned char c) {
    return c == ' ' || c == '-' ? '_' : static_cast<char>(std::tolower(c));
  });
  if (boundary.empty()) {
    // A way with no other meaning is a limit whose type is on its relation.
    bool bare = marked && std::ranges::all_of(t.items(), [](const auto &item) {
      auto &k = item.key();
      return one(k, {"maritime", "border_type", "admin_level", "source", "note",
                     "fixme", "description", "name", "ref", "created_by"}) ||
             k.starts_with("source:") || k.starts_with("name:");
    });
    if (!bare)
      return "";
  } else if (boundary != "maritime" &&
             !(boundary == "administrative" && marked))
    return "";
  // The normal baseline is the coastline, which the chart already draws.
  if (one(kind, {"baseline", "straight_baseline", "territorial_baseline"}))
    return str(t, "natural") == "coastline" ? "" : "StraightTerritorialSeaBaseline";
  if (one(kind, {"contiguous", "contiguous_zone"}))
    return "ContiguousZone";
  if (one(kind, {"eez", "exclusive_economic_zone", "economic"}))
    return "ExclusiveEconomicZone";
  if (one(kind, {"continental_shelf", "shelf"}))
    return "ContinentalShelfArea";
  // A state or municipal limit at sea does not bound a territorial sea.
  auto &level = str(t, "admin_level");
  if (one(level, {"", "2"}) &&
      (level == "2" || one(kind, {"territorial", "territorial_sea",
                                  "territorial_waters", "nation"})))
    return "TerritorialSeaArea";
  // boundary=maritime also groups fishing and protected areas.
  if (boundary == "maritime" && level.empty() &&
      (!marked || !str(t, "seamark:type").empty()))
    return "";
  return "AdministrationArea";
}
// Firing ranges, danger areas and training grounds. An explicit seamark type
// decides for itself, except a restricted area whose category is military.
bool practiceArea(const J &t) {
  auto &type = str(t, "seamark:type");
  return one(str(t, "military"),
             {"danger_area", "range", "firing_range", "shooting_range",
              "training_area", "exercise_area", "practice_area"}) &&
         (type.empty() ||
          (type == "restricted_area" &&
           str(t, "seamark:restricted_area:category") == "military"));
}
// The class that warns of explosives, or empty. S-101 has a category for
// minefields but none for unexploded ordnance.
string ordnance(const J &t) {
  for (auto &hazard : split(str(t, "hazard"))) {
    if (one(hazard, {"minefield", "mines", "sea_mines"}))
      return "RestrictedArea";
    if (one(hazard, {"unexploded_ordnance", "unexploded_ordinance", "uxo",
                     "explosives", "munitions", "munition", "ammunition"}))
      return "CautionArea";
  }
  return "";
}
// Buoys imported before OpenSeaMap settled on seamark tags use plain keys.
// Read them through the equivalent seamark group. Null when not applicable.
J plainBuoy(const J &t) {
  if (str(t, "seamark") != "buoy" || !str(t, "seamark:type").empty())
    return nullptr;
  auto &kind = str(t, "buoy");
  string type = kind.starts_with("lateral_")   ? "buoy_lateral"
                : kind.starts_with("cardinal_") ? "buoy_cardinal"
                : one(kind, {"special_purpose", "isolated_danger", "safe_water"})
                    ? "buoy_" + kind
                    : "";
  if (type.empty())
    return nullptr;
  J out = t;
  string group = "seamark:" + type + ":";
  out["seamark:type"] = type;
  if (type == "buoy_lateral" || type == "buoy_cardinal")
    out[group + "category"] = kind.substr(kind.find('_') + 1);
  for (auto &[k, v] : t.items()) {
    if (k == "buoy:colour" || k == "buoy:shape")
      out[group + k.substr(5)] = v;
    if (k.starts_with("topmark:") ||
        (k.starts_with("light:") && k != "light:description"))
      out["seamark:" + k] = v;
  }
  return out;
}
// The kind of a land region that has its own S-101 category, or zero.
int landRegion(const J &t) {
  static const map<string, int> wet = {{"fen", 1},       {"marsh", 2},
                                       {"saltmarsh", 2}, {"wet_meadow", 2},
                                       {"bog", 3},       {"string_bog", 3},
                                       {"swamp", 12}};
  if (str(t, "natural") == "wetland")
    if (auto i = wet.find(str(t, "wetland")); i != wet.end())
      return i->second;
  if (str(t, "landuse") == "salt_pond")
    return 15;
  if (str(t, "natural") == "stack")
    return 19;
  return 0;
}
// Material of a natural surface, as words of the bottom dictionary.
string material(const J &t) {
  auto &nature = str(t, "natural");
  if (one(nature, {"bare_rock", "rock", "stone"}))
    return "rock";
  if (nature == "shingle")
    return "pebbles";
  if (one(nature, {"sand", "mud"}))
    return nature;
  if (nature == "reef") {
    auto &kind = first(t, {"reef", "reef:type", "surface"});
    return one(kind, {"rocks", "bare_rock"}) ? "rock" : kind;
  }
  return str(t, "surface");
}
bool covers(const J &t) { return enabled(t, "tidal"); }
int productionArea(const J &t) {
  auto &power = str(t, "power");
  auto &industry = str(t, "industrial");
  if (str(t, "landuse") == "quarry")
    return 1;
  if (one(industry, {"mine"}))
    return 2;
  if (one(industry, {"oil", "refinery", "oil_refinery"}))
    return 5;
  if (industry == "sawmill")
    return 6;
  if (one(industry, {"oil_storage", "tank_farm"}))
    return 8;
  if (power == "plant") {
    auto &source = str(t, "plant:source");
    return source == "wind" ? 9 : source == "solar" ? 12 : 4;
  }
  return str(t, "man_made") == "works" ? 7 : 0;
}
bool railway(const J &t) {
  return one(str(t, "railway"), {"rail", "light_rail", "narrow_gauge",
                                 "preserved", "funicular", "monorail", "tram",
                                 "subway"}) &&
         !one(str(t, "service"), {"yard", "siding", "spur", "crossover"});
}
// A road or railway in a tube. Culverts and building passages are not.
bool tunnel(const J &t) {
  return str(t, "tunnel") == "yes" &&
         (t.contains("highway") || t.contains("railway"));
}
bool customs(const J &t) {
  return str(t, "amenity") == "customs" || str(t, "office") == "customs" ||
         (str(t, "office") == "government" &&
          str(t, "government") == "customs") ||
         str(t, "barrier") == "border_control" ||
         str(t, "amenity") == "border_control";
}
bool tideGauge(const J &t) {
  return str(t, "man_made") == "tide_gauge" ||
         (str(t, "man_made") == "monitoring_station" &&
          (enabled(t, "monitoring:tide_gauge") ||
           enabled(t, "monitoring:water_level")));
}
// Shore services that a crew would walk to. The empty string is no service.
string crewService(const J &t) {
  static const map<string, map<string, string>> kinds = {
      {"amenity",
       {{"toilets", "toilets"}, {"shower", "showers"}, {"drinking_water", "water"},
        {"water_point", "water"}, {"pharmacy", "pharmacy"}, {"doctors", "doctor"},
        {"clinic", "hospital"}, {"hospital", "hospital"}, {"bus_station", "transport"},
        {"taxi", "transport"}, {"waste_disposal", "waste"}}},
      {"shop",
       {{"supermarket", "groceries"}, {"convenience", "groceries"},
        {"general", "groceries"}, {"bakery", "groceries"}, {"laundry", "laundry"},
        {"gas", "bottled_gas"}}},
      {"railway", {{"station", "transport"}, {"halt", "transport"}}},
      {"public_transport", {{"station", "transport"}}}};
  if (one(str(t, "access"), {"private", "no"}))
    return {};
  for (auto &[key, values] : kinds)
    if (auto i = values.find(str(t, key)); i != values.end())
      return i->second;
  return {};
}
string safetyEquipment(const J &t) {
  static const map<string, string> kinds = {
      {"life_ring", "life_ring"},       {"rescue_buoy", "life_ring"},
      {"throw_bag", "throw_line"},      {"throw_line", "throw_line"},
      {"rescue_equipment", "rescue_equipment"},
      {"phone", "phone"},               {"defibrillator", "defibrillator"},
      {"first_aid_kit", "first_aid"}};
  auto i = kinds.find(str(t, "emergency"));
  return i == kinds.end() ? string() : i->second;
}
string webAddress(const J &t, std::initializer_list<string> keys) {
  auto &s = first(t, keys);
  return s.starts_with("https://") || s.starts_with("http://") ? s : string();
}
// Stations that publish what they measure or see.
vector<pair<string, string>> liveData(const J &t) {
  vector<pair<string, string>> out;
  auto cam = webAddress(t, {"contact:webcam", "webcam"});
  auto page = webAddress(t, {"url", "website", "contact:website"});
  if (cam.empty() && str(t, "man_made") == "surveillance" &&
      str(t, "surveillance:type") == "webcam")
    cam = page;
  if (!cam.empty())
    out.push_back({"webcam", cam});
  if (page.empty())
    return out;
  if (tideGauge(t) || str(t, "seamark:type") == "waterway_gauge")
    out.push_back({"water_level", page});
  if (str(t, "man_made") == "weather_station" ||
      (str(t, "man_made") == "monitoring_station" && enabled(t, "monitoring:weather")))
    out.push_back({"weather", page});
  return out;
}
// The sports of an area set aside for them, from a list of plain words.
vector<string> waterSports(const J &t) {
  static const map<string, string> kinds = {
      {"kitesurfing", "kitesurfing"}, {"kite_surfing", "kitesurfing"},
      {"kitesurf", "kitesurfing"},    {"windsurfing", "windsurfing"},
      {"windsurf", "windsurfing"},    {"surfing", "surfing"},
      {"rowing", "rowing"},           {"water_ski", "water_ski"},
      {"water_skiing", "water_ski"},  {"waterskiing", "water_ski"},
      {"wakeboarding", "water_ski"},  {"wakeboard", "water_ski"},
      {"jet_ski", "jet_ski"},         {"jetski", "jet_ski"},
      {"parasailing", "parasailing"}, {"canoe", "paddling"},
      {"kayak", "paddling"},          {"canoe_polo", "paddling"},
      {"dragon_boat", "paddling"},    {"sailing", "sailing"}};
  vector<string> out;
  // A lake, a club or a shop that lists its sports is not a course.
  if (!one(str(t, "leisure"), {"", "pitch", "track", "water_sports"}) ||
      !one(str(t, "natural"), {"", "beach"}) || t.contains("shop") ||
      t.contains("club") || t.contains("amenity") || t.contains("building") ||
      t.contains("waterway") || t.contains("tourism") || t.contains("office") ||
      t.contains("landuse") || t.contains("highway"))
    return out;
  for (auto &word : split(str(t, "sport")))
    if (auto i = kinds.find(word); i != kinds.end() &&
        std::ranges::find(out, i->second) == out.end())
      out.push_back(i->second);
  return out;
}
// Things for the crew ashore. They never displace an aid or a hazard.
bool ashore(const string &kind) {
  return one(kind, {"osea:CrewService", "osea:SafetyEquipment", "osea:LiveData"});
}
// Places where a crew steps ashore.
bool landing(const J &t) {
  return str(t, "leisure") == "marina" || str(t, "leisure") == "slipway" ||
         enabled(t, "harbour") || enabled(t, "harbor") ||
         one(str(t, "seamark:type"), {"harbour", "small_craft_facility", "berth",
                                      "mooring", "anchorage"}) ||
         one(str(t, "waterway"), {"dock", "boatyard", "fuel", "access_point", "slipway"}) ||
         (enabled(t, "mooring") && str(t, "mooring") != "private");
}
bool pointOnly(const Object &o) {
  return std::ranges::all_of(o.roles, [&](auto &r) {
    return one(r.kind, {"Helipad", "Spring", "DistanceMark", "osea:NoticeMark",
                        "osea:CrewService", "osea:SafetyEquipment",
                        "osea:LiveData"}) ||
           (r.kind == "LandRegion" && cave(o.tags));
  });
}
// Closed ways of these objects are rings of a line, never areas. A structure
// that also carries a limit keeps its own footprint.
bool lineOnly(const J &t) {
  return one(str(t, "seamark:type"), {"wall", "oil_barrier"}) ||
         (str(t, "seamark:type").empty() && str(t, "man_made").empty() &&
          !maritimeLimit(t).empty());
}
Roles classify(const J &t) {
  if (auto buoy = plainBuoy(t); !buoy.is_null())
    return classify(buoy);
  Roles out;
  auto role = [&](string kind, double near = 0) {
    for (auto &r : out)
      if (r.kind == kind) {
        if (near == 0)
          r.near = 0;
        return;
      }
    out.push_back({std::move(kind), near});
  };
  auto &w = str(t, "waterway");
  auto &man = str(t, "man_made");
  auto &m = str(t, "seamark:type");
  auto &a = str(t, "amenity");
  auto &nature = str(t, "natural");
  auto &place = str(t, "place");
  auto &l = str(t, "leisure");
  auto &waterType = str(t, "water");
  auto &loc = str(t, "location");
  auto &power = str(t, "power");
  auto &shop = str(t, "shop");
  auto &b = str(t, "building");
  bool building = buildingFootprint(t);
  // Most urban footprints carry just the building and address tags. Never
  // shortcut a structure whose building value itself identifies a landmark.
  if (building &&
      !one(b, {"church", "chapel", "cathedral", "basilica", "castle", "fort",
               "fortress", "monastery", "lighthouse"}) &&
      std::ranges::all_of(t.items(), [](const auto &item) {
        auto &k = item.key();
        return k == "building" || k.starts_with("addr:") ||
               k.starts_with("building:") || k.starts_with("roof:") ||
               one(k, {"source", "height", "start_date", "name", "ref"});
      }))
    return {{"Building"}};
  bool submerged = loc == "underwater" || enabled(t, "submarine");
  bool exposed = loc == "offshore" || submerged;
  bool marine = prefix(t, "seamark:") || enabled(t, "marine") ||
                enabled(t, "maritime") || enabled(t, "harbour") ||
                enabled(t, "harbor") || enabled(t, "maxheight:boat") ||
                enabled(t, "maxheight:marine");
  auto &marks = policy.at("marks");
  // A named rocky islet owns its label. Keep any rock hazard as a
  // co-located component, independent of the foundation surface.
  if (island(t) && named(t))
    role("LandArea");
  if (m == "mooring") {
    static const map<string, string> kinds = {{"pile", "Pile"},
                                              {"bollard", "Bollard"},
                                              {"buoy", "MooringBuoy"},
                                              {"mooring_buoy", "MooringBuoy"},
                                              {"dolphin", "Dolphin"},
                                              {"deviation_dolphin", "Dolphin"},
                                              {"mooring_dolphin", "Dolphin"},
                                              {"post", "Pile"},
                                              {"wall", "ShorelineConstruction"}};
    auto i = kinds.find(str(t, "seamark:mooring:category"));
    role(one(str(t, "seamark:mooring:category"),
             {"field", "area", "mooring_area", "mooring_field"})
             ? "MooringArea"
         : i == kinds.end() ? "osea:Mooring"
                            : i->second);
  } else if (marks.contains(m))
    role(markClass(t, m));
  // Some OpenSeaMap objects have the typed attribute group but no type tag,
  // or type only the light carried by a tagged buoy or beacon.
  if ((m.empty() || one(m, {"light", "light_minor", "light_major"})) &&
      marine) {
    for (auto &[k, v] : t.items())
      if (k.starts_with("seamark:")) {
        auto n = k.substr(8, k.find(':', 8) - 8);
        // The tower group of a lighthouse describes the lighthouse.
        if (n == "beacon_special_purpose" && towerGroup(t) && lighthouse(t))
          continue;
        if (n != "topmark" && marks.contains(n) &&
            (k.find(':', 8) != string::npos || v == "yes"))
          role(markClass(t, n));
      }
  }
  if (one(man, {"lighthouse", "beacon"}) || b == "lighthouse")
    role("Landmark");
  if (man == "offshore_platform")
    role("OffshorePlatform");
  if (power == "generator" && str(t, "generator:source") == "wind")
    role("WindTurbine", exposed ? 0 : 350);
  // Turbines and wave machines stand or float in the water itself. A tidal
  // barrage is a dam.
  if (power == "generator" &&
      (str(t, "generator:source") == "wave" ||
       (str(t, "generator:source") == "tidal" &&
        str(t, "generator:method") != "barrage")))
    role("Obstruction", -1);
  if (one(man, {"petroleum_well", "wellhead"}) && exposed)
    role("Obstruction");
  if (one(man, {"tower", "chimney", "mast", "flagpole", "communication_tower",
                "communications_tower", "windmill", "obelisk", "flare"}) ||
      str(t, "attraction") == "big_wheel")
    role("Landmark", 1000);
  if (man == "torii" && named(t))
    role("Landmark", 350);
  if (man == "water_tower")
    role("SiloTank", 1000);
  if (one(man, {"storage_tank", "silo", "gasometer"}) && !submerged)
    role("SiloTank", 300);
  auto &historic = str(t, "historic");
  if (one(historic,
          {"castle", "fort", "fortress", "fortification", "martello_tower"}) ||
      one(b, {"castle", "fort", "fortress"}) || t.contains("castle_type") ||
      t.contains("fortification_type"))
    role("FortifiedStructure", policy.at("landmarkMetres"));
  if (church(t))
    role("Landmark", policy.at("churchMetres"));
  auto &aero = str(t, "aeroway");
  if (one(aero, {"aerodrome", "airport", "airfield", "heliport"}))
    role("AirportAirfield", policy.at("airportMetres"));
  bool seaplane = one(aero, {"seaplane_landing_site", "seaplane_base"}) ||
                  (aero == "runway" && str(t, "surface") == "water");
  if (seaplane)
    role("SeaplaneLandingArea", policy.at("airportMetres"));
  else if (aero == "runway")
    role("Runway", policy.at("airportMetres"));
  if (aero == "helipad")
    role("Helipad", 1000);
  if (one(historic,
          {"tower", "city_gate", "monastery", "lighthouse", "windmill"}) ||
      b == "monastery")
    role("Landmark", 1500);
  // A plaque is too small to see from the water, whatever historic value
  // it carries.
  bool plaque = one(str(t, "memorial"), {"plaque", "blue_plaque"}) ||
                one(str(t, "memorial:type"), {"plaque", "blue_plaque"});
  if (one(historic, {"ruins", "archaeological_site", "citywalls", "aqueduct",
                     "memorial", "wayside_cross"}) &&
      named(t) && !(plaque && one(historic, {"memorial", "wayside_cross"})))
    role("Landmark", 350);
  if (historic == "monument" && !plaque)
    role("Landmark", 650);
  if (str(t, "historic") == "wreck" || man == "wreck" || enabled(t, "wreck"))
    role("Wreck", exposed ? 0 : 300);
  // A rock that covers is a hazard. One with an explicit seamark type is
  // classified above.
  bool plain = m.empty() || !marks.contains(m);
  if (plain && covers(t) && one(nature, {"stone", "rock", "bare_rock"}))
    role("UnderwaterAwashRock", -1);
  else if (nature == "stone")
    role("osea:CoastalRock", exposed ? 0 : -1);
  else if (one(nature, {"rock", "bare_rock"}))
    role("osea:CoastalRock", exposed ? 0 : 80);
  if (nature == "cliff")
    role("SlopeTopline", 200);
  // OSM reefs and shoals state a danger but seldom a depth.
  if (one(nature, {"reef", "shoal"}))
    role(one(m, {"rock", "obstruction", "wreck", "foul_ground"})
             ? "osea:Shoal"
             : "Obstruction");
  if (nature == "wetland" && str(t, "wetland") == "mangrove")
    role("Obstruction", -1);
  if (nature == "wetland" && str(t, "wetland") == "reedbed")
    role("Vegetation", -1);
  if (int region = landRegion(t))
    role("LandRegion", region == 19 ? 500 : 200);
  if (nature == "glacier")
    role("IceArea", 500);
  if (one(nature, {"spring", "hot_spring"}))
    role("Spring", -1);
  if (cave(t))
    role("LandRegion", policy.at("caveMetres"));
  if (beach(t))
    role("LandRegion", 350);
  else if (one(nature, {"sand", "mud", "shingle"}))
    role(covers(t) ? "SeabedArea" : "osea:ShoreSediment", 200);
  if (nature == "wetland" && str(t, "wetland") == "tidalflat")
    role(codes(material(t), policy.at("bottom")).empty() ? "osea:IntertidalArea"
                                                         : "SeabedArea");
  if (nature == "coastline" && named(t) && place.empty())
    role("Coastline");
  if (one(nature, {"bay", "strait", "sea", "fjord", "sound", "cove", "inlet",
                   "gulf", "bight", "lagoon", "channel", "ocean"}) ||
      one(place, {"sea", "ocean", "bay", "strait", "fjord", "sound", "gulf",
                  "channel", "lagoon"}) ||
      one(waterType, {"lagoon", "sea", "bay", "strait", "fjord", "sound",
                      "cove", "inlet", "gulf", "ocean"}))
    role("SeaAreaNamedWaterArea");
  if (one(nature, {"cape", "headland", "peninsula"}) || place == "peninsula")
    role("LandRegion");
  if (island(t))
    role("LandArea");
  if (one(place, {"archipelago", "island_group", "islands"}))
    role("IslandGroup");
  bool terrain = one(nature, {"peak", "saddle", "hill", "volcano", "ridge",
                              "cliff", "mountain_pass", "knoll", "rock"}) ||
                 man == "survey_point" || enabled(t, "mountain_pass") ||
                 island(t);
  bool spot = t.contains("ele") &&
              (terrain || std::ranges::all_of(t.items(), [](auto &item) {
                 auto &k = item.key();
                 return one(k, {"ele", "name", "source", "ref", "note",
                                "description", "survey:date", "fixme"}) ||
                        k.starts_with("name:") || k.starts_with("source:");
               }));
  if (spot && !submerged)
    role("LandElevation");
  if (!t.contains("boundary") && !t.contains("type") && named(t)) {
    if (one(place, {"city", "town"}))
      role("LandRegion");
    if (one(place, {"village", "suburb"}))
      role("LandRegion", 2200);
    if (one(place, {"hamlet", "locality", "neighbourhood", "quarter"}))
      role("LandRegion", 700);
    if (!spot && one(nature, {"peak", "hill", "volcano"}))
      role("LandRegion",
           number(str(t, "ele")).value_or(0) >= 300 ? 8000 : 3000);
  }
  if (one(w, {"river", "riverbank"}) || waterType == "river")
    role("River");
  if (w == "stream" && boatEvidence(t))
    role("River");
  if (one(str(t, "route"), {"motorboat", "waterway"}))
    role("osea:Waterway");
  if (w == "canal" || waterType == "canal")
    role("Canal");
  if (w == "tidal_channel" || one(waterType, {"channel", "tidal_channel"}))
    role("Tideway");
  if (one(w, {"dock", "basin"}) || one(waterType, {"dock", "basin"}))
    role("DockArea");
  if (one(waterType, {"lake", "reservoir"}) || str(t, "landuse") == "reservoir")
    role("Lake");
  if (one(w, {"lock_gate", "sluice_gate"}))
    role("Gate");
  if (w == "lock" || enabled(t, "lock") || waterType == "lock")
    role("LockBasin");
  if (one(w, {"dam", "weir"}))
    role("Dam");
  if (w == "waterfall")
    role("Waterfall");
  if (w == "rapids" || nature == "rapids" || enabled(t, "rapids"))
    role("Rapids");
  if (enabled(t, "ford") || str(t, "highway") == "ford")
    role("osea:Ford", -1);
  if (l == "fishing")
    role("osea:FishingSite", -1);
  if (a == "fuel" && !fuel(t) && str(t, "boat") != "no")
    role("osea:FuelLocation", -2);
  bool launch = one(str(t, "whitewater"), {"put_in", "egress", "put_in;egress",
                                           "egress;put_in", "access"});
  if ((enabled(t, "whitewater") && !launch) || prefix(t, "whitewater:"))
    role("osea:Whitewater");
  if (one(man, {"pile", "mooring_post"}))
    role("Pile", -1);
  if (one(man, {"buoy", "navigation_mark", "fairway_beacon"}) ||
      (enabled(t, "buoy") && !m.starts_with("buoy_")) ||
      // Approach lights and other airport equipment are not aids afloat.
      (t.contains("navigationaid") && aero != "navigationaid"))
    role("osea:Waterway");
  if (one(w, {"water_point",
              "service_station",
              "fuel_station",
              "chandlery",
              "marina",
              "harbour",
              "harbor",
              "port",
              "bollard",
              "quay",
              "water_level",
              "sluice",
              "sluice_valve",
              "boat_holding_area",
              "lock_chamber",
              "link",
              "junction",
              "navigation_aid",
              "swing_bridge",
              "fish_pass",
              "towpath_crossing",
              "boat_ramp",
              "ferry",
              "landing_stage",
              "floating_dock",
              "obstruction",
              "waterfall_dam"}))
    role("osea:Waterway");
  if (w == "fairway" || str(t, "route") == "fairway" ||
      str(t, "seaway") == "fairway")
    role("Fairway");
  if (w == "milestone")
    role("DistanceMark");
  if (one(w, {"sign", "traffic_sign", "waterway_sign", "navigation_sign"}) ||
      t.contains("waterway:sign"))
    role("osea:NoticeMark");
  if (one(w, {"turning_point", "turning_basin", "turning_circle", "winding_hole"}) ||
      one(waterType, {"turning_basin", "winding_hole"}))
    role("osea:TurningBasin");
  if (w == "portage" || enabled(t, "portage") || str(t, "route") == "portage" ||
      str(t, "canoe") == "portage")
    role("osea:Portage");
  if (one(w, {"navigation_marker", "signal", "marker", "boat_pass", "fish_pass",
              "boat_hook", "floodgate", "boat_lift", "crossing"}))
    role("osea:Waterway");
  if (str(t, "route") == "ferry" ||
      one(str(t, "ferry"), {"cable", "chain", "free_moving"}))
    role("FerryRoute");
  if (one(man, {"harbour", "harbor", "shipyard"}) || enabled(t, "harbour") ||
      enabled(t, "harbor") || enabled(t, "port") || l == "marina" ||
      one(str(t, "landuse"), {"harbour", "port"}) ||
      one(str(t, "industrial"), {"port", "shipyard"}) ||
      str(t, "military") == "naval_base" ||
      a == "ferry_terminal" || t.contains("seamark:harbour:category") ||
      t.contains("seamark:harbour_facility:category"))
    role("HarbourFacility");
  if (one(man, {"pier_dolphin", "dolphin"}))
    role("Dolphin");
  if (man == "bollard")
    role("Bollard");
  if (man == "pontoon" || w == "pontoon" ||
      (man == "pier" && enabled(t, "floating")))
    role("Pontoon");
  else if (policy["shore"].contains(man) || policy["shore"].contains(w) ||
           l == "slipway")
    role("ShorelineConstruction");
  if (man == "embankment")
    role("ShorelineConstruction", 100);
  if (man == "crane") {
    bool lift =
        one(str(t, "crane:type"), {"ship_lift", "boat_lift", "travel_lift"});
    role("Crane", lift ? 0 : 100);
    if (lift)
      role("SmallCraftFacility");
  }
  if (one(str(t, "barrier"), {"sea_wall", "seawall"}) ||
      str(t, "wall") == "seawall")
    role("ShorelineConstruction", 100);
  if (man == "causeway" || str(t, "embankment") == "causeway")
    role("Causeway", -1);
  if (man == "dyke" || str(t, "embankment") == "dyke")
    role("Dyke", 200);
  if (one(str(t, "barrier"), {"floating_boom"}) ||
      one(w, {"floating_barrier"}) || one(man, {"floating_barrier"}))
    role("Obstruction", -1);
  if (tunnel(t))
    role("Tunnel", -1);
  if (customs(t))
    role("Checkpoint", 200);
  if (tideGauge(t))
    role("SignalStationWarning", 50);
  if (power == "plant" &&
      ((exposed && one(str(t, "plant:source"), {"wind", "solar"})) ||
       str(t, "plant:source") == "wave" ||
       (str(t, "plant:source") == "tidal" && str(t, "plant:method") == "stream")))
    role("OffshoreProductionArea", exposed ? 0 : -1);
  else if (productionArea(t))
    role("ProductionStorageArea", 500);
  if (power == "substation" && exposed)
    role("OffshorePlatform");
  if (l == "swimming_area")
    role("RestrictedArea", -1);
  if ((enabled(t, "anchorage") && str(t, "anchorage") != "restricted") ||
      w == "anchorage" || l == "anchorage" || man == "anchorage" ||
      enabled(t, "seamark:anchorage") ||
      t.contains("seamark:anchorage:category"))
    role("AnchorageArea");
  bool field = one(w, {"mooring_area", "mooring_field"}) ||
               one(l, {"mooring", "mooring_area", "mooring_field"}) ||
               one(man, {"mooring_area", "mooring_field"}) ||
               enabled(t, "mooring_area") || enabled(t, "mooring_field") ||
               one(str(t, "mooring"),
                   {"area", "field", "buoy_field", "mooring_field"}) ||
               (enabled(t, "mooring") && str(t, "area") == "yes" &&
                man.empty() && !building && l.empty()) ||
               prefix(t, "seamark:mooring_area:");
  // Who may moor at a quay is a fact about the quay, not a second object.
  bool quay = std::ranges::any_of(out, [](auto &r) {
    return one(r.kind, {"ShorelineConstruction", "Pontoon"});
  });
  if (field)
    role("MooringArea");
  else if (m != "mooring" && !quay && (enabled(t, "mooring") || w == "mooring"))
    role("osea:Mooring");
  if (!bottom(t).empty() || nature == "seabed")
    role("SeabedArea", marine || t.contains("seabed") || nature == "seabed" ||
                               w == "anchorage"
                           ? 0
                           : -1);
  if (t.contains("berth") || w == "berth" || enabled(t, "mooring:visitor"))
    role("Berth");
  if (fuel(t) || t.contains("seamark:small_craft_facility:category") ||
      str(t, "seamark:small_craft_facility") == "fuel_station" ||
      one(w, {"fuel", "boatyard", "boat_lift", "boat_repair", "pump_out",
              "water_point", "sanitary_dump_station", "slipway"}) ||
      one(a, {"boat_rental", "boat_storage", "boat_sharing", "boat_repair"}) ||
      one(shop, {"boat_repair", "chandlery", "boat_equipment", "ship_chandler"}) ||
      one(str(t, "craft"), {"sailmaker", "boatbuilder"}) ||
      !harbourServices(t).empty() ||
      (shop == "boat" &&
       (enabled(t, "boat:parts") || enabled(t, "boat:repair"))) ||
      l == "slipway" || l == "sailing_club" ||
      (str(t, "club") == "sailing") || m == "bunker_station" ||
      (one(a, {"drinking_water", "sanitary_dump_station", "charging_station",
               "water_point"}) &&
       boat(t)))
    role("SmallCraftFacility");
  if (str(t, "canoe").find("put_in") != string::npos ||
      str(t, "canoe").find("take_out") != string::npos ||
      str(t, "canoe").find("launch") != string::npos || launch ||
      w == "access_point")
    role("osea:PaddleAccess");
  if (one(str(t, "tourism"), {"camp_site", "camp_pitch", "wilderness_hut"}) &&
      (boat(t) || enabled(t, "canoe") || enabled(t, "kayak") ||
       one(str(t, "camp_site"), {"canoe", "boat"}) ||
       one(str(t, "access"), {"boat", "canoe"})))
    role("osea:BoatCampsite", 200);
  if (str(t, "sport") == "scuba_diving" && l != "swimming_pool" &&
      l != "sports_centre" && !enabled(t, "indoor") &&
      (enabled(t, "scuba_diving:divespot") ||
       (shop.empty() && a.empty() && !building && !t.contains("club") &&
        !t.contains("tourism"))))
    role("osea:DiveSite", enabled(t, "scuba_diving:divespot") ? 0 : -1);
  if (!waterSports(t).empty())
    role("osea:WaterSportsArea", -1);
  if (enabled(t, "ice_road") || enabled(t, "winter_road"))
    role("osea:IceRoad", -1);
  if (auto kind = safetyEquipment(t); !kind.empty())
    role("osea:SafetyEquipment",
         one(kind, {"life_ring", "throw_line", "rescue_equipment"}) ? 100 : -4);
  if (!liveData(t).empty())
    role("osea:LiveData", tideGauge(t) ? 50 : 300);
  // A service of the harbour itself is a small craft facility.
  if (!crewService(t).empty() &&
      std::ranges::none_of(out, [](auto &r) {
        return one(r.kind, {"SmallCraftFacility", "HarbourFacility"});
      })) {
    role("osea:CrewService", -4);
  }
  if (one(str(t, "emergency"),
          {"marine_rescue", "lifeboat_station", "water_rescue",
           "water_rescue_station"}))
    role("RescueStation");
  if (str(t, "emergency") == "lifeguard")
    role("RescueStation", 250);
  if (one(str(t, "emergency"), {"coastguard", "coast_guard"}))
    role("CoastGuardStation");
  if (str(t, "landuse") == "aquaculture" || t.contains("aquaculture"))
    role("MarineFarmCulture", -1);
  bool designated = reserve(t);
  bool anchorRule = enabled(t, "no_anchoring") || str(t, "anchorage") == "no" ||
                    t.contains("anchoring") ||
                    t.contains("anchorage:conditional") ||
                    t.contains("anchoring:conditional") ||
                    str(t, "anchorage") == "restricted" ||
                    t.contains("seamark:anchorage:restriction") ||
                    t.contains("seamark:mooring_area:restriction") ||
                    t.contains("seamark:restricted_area:restriction");
  if (designated || anchorRule || t.contains("maxspeed:boat") ||
      t.contains("fishing:conditional") || t.contains("boat:conditional") ||
      t.contains("motorboat:conditional") ||
      (!t.contains("highway") &&
       (str(t, "boat") == "no" || str(t, "motorboat") == "no" ||
        str(t, "entry") == "no" || str(t, "fishing") == "no")))
    role("RestrictedArea", marine || designated || anchorRule || water(t) ||
                                   t.contains("boat:conditional")
                               ? 0
                               : -1);
  if (man == "bridge" || enabled(t, "bridge") || enabled(t, "bridge:movable") ||
      t.contains("maxheight:marine") || t.contains("maxheight:boat") ||
      prefix(t, "seamark:bridge:"))
    role("Bridge", marine ? 0 : -1);
  bool cable = power == "cable" || str(t, "telecom") == "cable" ||
               one(str(t, "communication"), {"line", "cable"});
  if (submerged && cable)
    role("CableSubmarine");
  // A crossing, or a relative layer of -1, does not establish depth or
  // installation method. Preserve the mapped line without guessing either.
  if (cable && !submerged && loc != "underground" && !enabled(t, "tunnel") &&
      std::none_of(out.begin(), out.end(), [](auto &r) {
        return one(r.kind, {"CableSubmarine", "CableOverhead", "CableArea"});
      }))
    role(loc == "overhead" ? "CableOverhead" : "osea:CableCrossing", -1);
  if (submerged && man == "pipeline")
    role("PipelineSubmarineOnLand");
  if (!submerged && loc != "underground" && !enabled(t, "tunnel")) {
    if (one(power, {"line", "minor_line"}))
      role("CableOverhead", -1);
    if (man == "pipeline" && loc == "overhead")
      role("PipelineOverhead", -1);
    if (one(str(t, "aerialway"), {"cable_car", "gondola", "chair_lift",
                                  "mixed_lift", "goods", "zip_line"}))
      role("Conveyor", -1);
  }
  if (named(t) &&
      (water(t) ||
       one(waterType, {"pond", "pool", "oxbow", "reflecting_pool"})) &&
      std::ranges::none_of(out, [](auto &r) {
        return one(r.kind, {"Lake", "Canal", "River", "Tideway", "DockArea",
                            "SeaAreaNamedWaterArea"});
      }))
    role("SeaAreaNamedWaterArea");
  if (water(t) && out.empty())
    role("osea:Water");
  for (auto n :
       {"daymark", "radar_reflector", "radar_transponder", "fog_signal", "ais"})
    if (prefix(t, "seamark:"s + n + ":") || enabled(t, "seamark:"s + n))
      role(marks[n].get<string>());
  bool light = one(m, {"light", "light_major", "light_minor"}) ||
               prefix(t, "seamark:light:") || enabled(t, "seamark:light");
  if (light)
    role("light");
  if (practiceArea(t)) {
    // One area, one outline. A nature reserve keeps its own designation.
    if (!m.empty() && !designated)
      std::erase_if(out, [](auto &r) { return r.kind == "RestrictedArea"; });
    role("MilitaryPracticeArea", m.empty() ? -3 : 0);
  }
  if (auto kind = ordnance(t); !kind.empty())
    role(kind, m.empty() ? -3 : 0);
  // An explosives dump mapped inside another area, usually a restricted one.
  if (m != "dumping_ground" && !str(t, "seamark:dumping_ground:category").empty())
    role("DumpingGround");
  // A structure that also carries a limit stays the primary component.
  if (auto limit = maritimeLimit(t); !limit.empty())
    role(limit);
  if ((!m.empty() && !marks.contains(m) &&
       !one(m, {"light", "light_major", "light_minor", "bunker_station"})) ||
      (std::none_of(out.begin(), out.end(),
                    [](auto &r) {
                      return r.near == 0 ||
                             one(r.kind, {"osea:BoatCampsite", "osea:DiveSite",
                                          "osea:WaterSportsArea"});
                    }) &&
       (marine || boat(t) || prefix(t, "vhf:") || prefix(t, "boat:") ||
        prefix(t, "marine:") || prefix(t, "mooring:") ||
        prefix(t, "harbour:") || prefix(t, "waterway:") ||
        t.contains("maxdraught") || t.contains("maxdraft") ||
        t.contains("harbourmaster") || t.contains("vhf"))))
    role("osea:Nautical");
  if (out.empty() && !building && roadClass(str(t, "highway")) &&
      !enabled(t, "tunnel") && str(t, "area") != "yes" &&
      loc != "underground" &&
      !one(str(t, "service"), {"driveway", "parking_aisle", "drive-through"}))
    role("Road");
  if (out.empty() && !building && railway(t) && !enabled(t, "tunnel") &&
      str(t, "area") != "yes" && loc != "underground")
    role("Railway");
  // A shop, a surgery or a webcam does not replace its building.
  if (building && std::ranges::all_of(out, [](auto &r) { return ashore(r.kind); }))
    role("Building");
  return out;
}

J report() {
  J r = {{"candidates", 0},
         {"retained", 0},
         {"waterCorrections", J::array()},
         {"rejectedNautical", J::array()}};
  for (auto k : {"candidateFamilies", "families", "rejections", "mapped",
                 "preserved", "unknown", "excluded", "missingMandatory",
                 "mappedSource", "unmappedPreserved"})
    r[k] = J::object();
  return r;
}
J names(const J &t) {
  J out = J::array();
  string s = first(t, {"name", "seamark:name", "name:en", "bridge:name",
                       "lock_name", "loc_name", "int_name", "official_name",
                       "short_name", "alt_name"});
  auto &languages = policy["languages"];
  string language;
  for (auto &[k, v] : t.items())
    if (k.starts_with("name:") && languages.contains(k.substr(5))) {
      if (s.empty())
        s = v.get<string>();
      if (v == s)
        language = language.empty() ? str(languages, k.substr(5)) : "und";
    }
  // A script or regional qualifier is still a real name. Keep the
  // original qualified language tag in the source map.
  if (s.empty())
    for (auto &[k, v] : t.items())
      if (k.starts_with("name:") && k != "name:etymology" &&
          k != "name:pronunciation" &&
          languages.contains(k.substr(5, k.find_first_of("-_", 5) - 5))) {
        s = v.get<string>();
        language = str(languages, k.substr(5, k.find_first_of("-_", 5) - 5));
        break;
      }
  if (s.find_first_not_of(" \r\n\t") == string::npos)
    return out;
  out.push_back({{"name", s},
                 {"language", language.empty() ? "und" : language},
                 {"nameUsage", 1}});
  auto &en = str(t, "name:en");
  if (!en.empty() && en != s)
    out.push_back({{"name", en}, {"language", "eng"}, {"nameUsage", 2}});
  for (auto &[k, v] : t.items())
    if (k.starts_with("name:") && k != "name:en" && v != s && v != en &&
        languages.contains(k.substr(5)))
      out.push_back({{"name", v},
                     {"language", languages.at(k.substr(5))},
                     {"nameUsage", 2}});
  return out;
}
namespace {
void validate(const string &kind, J &a, J &rep) {
  if (kind.starts_with("osea:"))
    return;
  auto &schema = bindings.at(kind);
  for (auto it = a.begin(); it != a.end();) {
    auto field = it.key();
    if (!schema.contains(field)) {
      add(rep["excluded"], "unsupported-binding/" + kind + "/" + field);
      it = a.erase(it);
      continue;
    }
    auto &spec = schema.at(field);
    auto &allowed = spec[2];
    auto &value = it.value();
    J values = value.is_array() ? value : J::array({value}), good = J::array();
    for (auto &v : values) {
      if (v.is_object())
        validate(field, v, rep);
      if (!v.is_null() && !allowed.empty() &&
          std::find(allowed.begin(), allowed.end(), v) == allowed.end())
        add(rep["unknown"], kind + "/" + field + "=" + v.dump());
      else
        good.push_back(v);
    }
    if (good.empty())
      it = a.erase(it);
    else {
      value = spec[1] == 1 ? good[0] : good;
      ++it;
    }
  }
  for (auto &[k, spec] : schema.items())
    if (spec[0] != 0 && !a.contains(k)) {
      add(rep["missingMandatory"], kind + "/" + k);
      a["osea:incomplete"].push_back(k);
    }
}
J codes(const string &s, const J &dict) {
  J out = J::array();
  for (auto &item : split(s))
    if (dict.contains(item))
      out.push_back(dict[item]);
  return out;
}
void lights(const J &t, vector<Component> &out) {
  auto groups = lightGroups(t);
  if (groups.empty())
    groups["0"] = J::object();
  J sectors = J::array();
  for (auto &[id, data] : groups) {
    J l = groups.contains("0") ? groups.at("0") : J::object();
    l.update(data);
    J rhythm = J::object(), a = J::object();
    auto &ch = str(l, "character");
    if (policy["rhythm"].contains(ch))
      rhythm["lightCharacteristic"] = policy["rhythm"][ch];
    if (auto n = number(str(l, "period")))
      rhythm["signalPeriod"] = *n;
    if (l.contains("group"))
      rhythm["signalGroup"] = J::array({l["group"]});
    auto c = codes(str(l, "colour"), policy["colors"]);
    if (!c.empty())
      a["colour"] = c;
    auto range = number(str(l, "range"));
    if (range)
      a["valueOfNominalRange"] = *range;
    if (l.contains("sector_start") || l.contains("sector_end")) {
      auto s = number(str(l, "sector_start")), e = number(str(l, "sector_end"));
      if (s && e && *s <= 360 && *e <= 360) {
        a["sectorLimit"]["sectorLimitOne"]["sectorBearing"] = *s;
        a["sectorLimit"]["sectorLimitTwo"]["sectorBearing"] = *e;
      }
      rhythm["lightSector"] = J::array({a});
      sectors.push_back(rhythm);
    } else if (id != "0" || groups.size() == 1) {
      if (!rhythm.empty())
        a["rhythmOfLight"] = rhythm;
      if (range)
        a["majorLight"] = *range >= 10;
      out.push_back({"LightAllAround", id, a});
    }
  }
  if (!sectors.empty())
    out.push_back(
        {"LightSectored", "sectors", {{"sectorCharacteristics", sectors}}});
}
// Region A shows red to port and green to starboard. Region B swaps them.
// Preferred channel marks carry the colour of the side they modify with a
// broad band of the other.
J lateralColours(int category, bool b) {
  bool red = (category == 1 || category == 3) != b;
  int side = red ? 3 : 4, band = red ? 4 : 3;
  return category <= 2 ? J::array({side}) : J::array({side, band, side});
}
int lateralCategory(const J &colours, bool b) {
  for (int category = 1; category <= 4; ++category)
    if (colours == lateralColours(category, b))
      return category;
  return 0;
}
// The colour sequence a lone lateral light implies. Composite group
// flashing (2+1) marks a preferred channel.
J lateralLight(const J &t) {
  auto c = lightColours(t);
  if (c.size() != 1 || !one(c[0], {"red", "green"}))
    return J::array();
  int side = c[0] == "red" ? 3 : 4, band = 7 - side;
  if (lightValue(t, "group").find("2+1") != string::npos)
    return J::array({side, band, side});
  return J::array({side});
}
void landmark(const J &t, J &a) {
  auto &table = policy.at("landmark");
  vector<int> category, function;
  auto add = [](vector<int> &v, const J &dict, const string &key) {
    for (auto &word : split(key))
      if (dict.contains(word) &&
          std::ranges::find(v, dict[word].get<int>()) == v.end())
        v.push_back(dict[word].get<int>());
  };
  // Explicit OpenSeaMap categories win. A structure tag comes before the
  // historic designation it may also carry.
  add(category, table["seamark"], str(t, "seamark:landmark:category"));
  if (category.empty())
    add(category, table["tower"], str(t, "tower:type"));
  if (category.empty())
    add(category, table["man_made"], str(t, "man_made"));
  if (category.empty())
    add(category, table["attraction"], str(t, "attraction"));
  if (category.empty() && str(t, "historic") == "memorial")
    add(category, table["memorial"], str(t, "memorial"));
  if (category.empty())
    add(category, table["historic"], str(t, "historic"));
  if (category.empty() && lighthouse(t))
    category.push_back(17);
  if (!category.empty())
    a["categoryOfLandmark"] = category;
  add(function, table["function"], str(t, "seamark:landmark:function"));
  if (lighthouse(t) && std::ranges::find(function, 33) == function.end())
    function.push_back(33);
  if (one(str(t, "man_made"), {"tower", "mast", "communication_tower",
                               "communications_tower"}))
    add(function, table["towerFunction"], str(t, "tower:type"));
  if (one(str(t, "man_made"),
          {"communication_tower", "communications_tower"}) &&
      std::ranges::find(function, 29) == function.end())
    function.push_back(29);
  if (church(t)) {
    bool chapel =
        str(t, "building") == "chapel" || str(t, "historic") == "chapel";
    if (chapel ||
        one(str(t, "building"), {"church", "cathedral", "basilica"}) ||
        one(str(t, "historic"), {"church", "cathedral"}))
      function.push_back(chapel ? 21 : 20);
  }
  if (!function.empty())
    a["function"] = function;
  // A lighthouse takes the colours of its tower group.
  auto colour = codes(str(t, "seamark:landmark:colour"), policy["colors"]);
  if (colour.empty() && towerGroup(t) && lighthouse(t))
    colour = codes(str(t, "seamark:beacon_special_purpose:colour"),
                   policy["colors"]);
  if (!colour.empty())
    a["colour"] = colour;
  auto &prominence = table["conspicuity"];
  auto &c = str(t, "seamark:landmark:conspicuity");
  if (prominence.contains(c))
    a["visualProminence"] = prominence[c];
}
// Kilometres unless the tag names another unit.
J waterwayDistance(const J &t) {
  auto text = first(t, {"seamark:distance_mark:distance", "distance", "milestone", "pk"});
  int unit = 3;
  auto &named = str(t, "seamark:distance_mark:units");
  static const vector<pair<string, int>> units = {
      {"km", 3}, {"nmi", 5}, {"mi", 4}, {"miles", 4}, {"NM", 5}, {"yd", 2}, {"m", 1}};
  static const map<string, int> words = {{"metres", 1},  {"yards", 2},
                                         {"kilometres", 3}, {"statute_miles", 4},
                                         {"nautical_miles", 5}};
  if (auto i = words.find(named); i != words.end())
    unit = i->second;
  for (auto &[suffix, code] : units)
    if (text.ends_with(suffix)) {
      text.resize(text.size() - suffix.size());
      while (text.ends_with(' '))
        text.pop_back();
      unit = code;
      break;
    }
  auto n = number(text);
  if (!n)
    return {};
  J out = {{"distanceUnitOfMeasurement", unit}, {"waterwayDistance", *n}};
  if (auto &from = first(t, {"distance:from", "waterway:name"}); !from.empty())
    out["referenceLocation"] = from;
  return out;
}
// European inland notice marks (CEVNI). One board can carry several, which
// the numbered groups list in order.
J notices(const J &t) {
  J out = J::array();
  auto read = [&](const string &group) {
    J sign = J::object();
    for (auto [key, field] : {pair{"category", "osea:noticeCategory"},
                              {"function", "osea:noticeFunction"},
                              {"system", "osea:noticeSystem"},
                              {"addition", "osea:noticeAddition"},
                              {"impact", "osea:noticeImpact"},
                              {"orientation", "osea:noticeOrientation"}}) {
      auto &value = str(t, group + key);
      if (value.empty())
        continue;
      if (one(string(key), {"addition", "impact"}))
        sign[field] = split(value);
      else
        sign[field] = value;
    }
    if (auto &text = str(t, group + "information"); !text.empty())
      sign["text"] = text;
    if (!sign.empty())
      out.push_back(sign);
  };
  read("seamark:notice:");
  for (int i = 1; i <= 9; ++i)
    read("seamark:notice:" + std::to_string(i) + ":");
  if (out.empty())
    if (auto &sign = first(t, {"waterway:sign", "ft_symbol"}); !sign.empty() && sign != "yes")
      out.push_back({{"osea:noticeCategory", sign}});
  return out;
}
// "no @ (Apr 1-Jul 31)" as an S-101 season and restriction.
vector<J> closures(const J &t) {
  static const map<string, int> months = {
      {"Jan", 1}, {"Feb", 2}, {"Mar", 3}, {"Apr", 4},  {"May", 5},  {"Jun", 6},
      {"Jul", 7}, {"Aug", 8}, {"Sep", 9}, {"Oct", 10}, {"Nov", 11}, {"Dec", 12}};
  static const vector<pair<string, int>> rules = {
      {"access:conditional", 7},    {"boat:conditional", 7},
      {"motorboat:conditional", 42}, {"anchorage:conditional", 1},
      {"anchoring:conditional", 1}, {"fishing:conditional", 3}};
  static const std::regex season(
      R"(^no ?@ ?\(? ?([A-Z][a-z]{2}) ?(\d{1,2})? ?- ?([A-Z][a-z]{2}) ?(\d{1,2})? ?\)?$)");
  vector<J> out;
  for (auto &[key, code] : rules) {
    std::smatch m;
    auto &text = str(t, key);
    if (!std::regex_match(text, m, season) || !months.contains(m[1]) ||
        !months.contains(m[3]))
      continue;
    auto date = [&](int month, const string &day) -> string {
      int d = day.empty() ? 0 : std::stoi(day);
      if (d > 31 || (!day.empty() && !d))
        return {};
      return std::format("----{:02}{}", month, d ? std::format("{:02}", d) : "--");
    };
    auto start = date(months.at(m[1]), m[2]), end = date(months.at(m[3]), m[4]);
    if (start.empty() || end.empty())
      continue;
    out.push_back({{"restriction", J::array({code})},
                   {"periodicDateRange",
                    J::array({{{"dateStart", start}, {"dateEnd", end}}})}});
  }
  return out;
}
// Limits on the vessel, in the attribute that S-101 gives each class.
void dimensions(const string &k, const J &t, J &a) {
  auto draught = limit(t, {"maxdraught", "maxdraft", "seamark:berth:maximum_draught"});
  auto length = limit(t, {"maxlength:boat", "maxlength", "seamark:berth:length"});
  auto beam = limit(t, {"maxbeam", "maxwidth:boat", "maxwidth"});
  auto set = [&](const char *field, std::optional<double> n) {
    if (n)
      a[field] = *n;
  };
  if (one(k, {"Berth", "DockArea", "MooringArea", "MooringBuoy", "Fairway",
              "RecommendedTrack"}))
    set("maximumPermittedDraught", draught);
  if (one(k, {"MooringArea", "MooringBuoy"}))
    set("maximumPermittedVesselLength", length);
  if (one(k, {"Berth", "DockArea"})) {
    set("horizontalClearanceLength", length);
    set("horizontalClearanceWidth", beam);
  }
  if (k == "Berth")
    set("minimumBerthDepth",
        limit(t, {"seamark:berth:minimum_depth", "seamark:berth:depth", "depth"}));
  if (k == "LockBasin") {
    set("horizontalLength", limit(t, {"lock:length", "length"}));
    set("horizontalWidth", limit(t, {"lock:width", "width"}));
    if (beam)
      a["horizontalClearanceFixed"]["horizontalClearanceValue"] = *beam;
  }
  if (k == "Gate" && beam)
    a["horizontalClearanceOpen"]["horizontalClearanceValue"] = *beam;
}
// What S-101 has no attribute for, stated by the tags of the same object.
void extras(Component &c, const J &t) {
  auto &k = c.kind;
  auto &a = c.attrs;
  auto keep = [&](const char *field, const string &value) {
    if (!value.empty())
      a[field] = value;
  };
  bool berthing = one(k, {"ShorelineConstruction", "Pontoon", "Berth", "MooringArea",
                          "MooringBuoy", "osea:Mooring", "Dolphin", "Pile", "Bollard"});
  if (berthing) {
    keep("osea:mooringPermission", str(t, "mooring"));
    if (a.contains("osea:mooringPermission") &&
        one(str(t, "access"), {"private", "no", "customers", "permit"}) &&
        str(t, "mooring") == "yes")
      a["osea:mooringPermission"] = str(t, "access");
  }
  if (berthing || one(k, {"HarbourFacility", "SmallCraftFacility", "AnchorageArea",
                          "LockBasin", "osea:BoatCampsite", "osea:CrewService"})) {
    keep("osea:maximumStay", str(t, "maxstay"));
    keep("osea:fee", str(t, "fee"));
  }
  if (one(k, {"River", "Canal", "Tideway", "LockBasin", "Gate", "Tunnel", "HarbourFacility",
              "ShorelineConstruction", "Pontoon", "osea:TurningBasin", "osea:Mooring"})) {
    // On a road or railway the general limits concern its own traffic.
    const bool traffic = !berthing && (t.contains("highway") || t.contains("railway"));
    auto boats = [&](std::initializer_list<string> keys, std::initializer_list<string> general) {
      auto n = limit(t, keys);
      return n || traffic ? n : limit(t, general);
    };
    for (auto [field, n] :
         {pair{"osea:maximumDraught", limit(t, {"maxdraught", "maxdraft"})},
          {"osea:maximumLength", boats({"maxlength:boat"}, {"maxlength", "seamark:turning_basin:clearance_width"})},
          {"osea:maximumBeam", boats({"maxbeam", "maxwidth:boat"}, {"maxwidth"})},
          {"osea:maximumHeight", boats({"maxheight:marine", "maxheight:boat"}, {"maxheight"})}})
      // A width or height on a pier usually concerns its road.
      if (n && (!berthing || one(string(field), {"osea:maximumDraught", "osea:maximumLength"})))
        a[field] = *n;
  }
  // S-101 states a speed only for areas. A canal is usually a line.
  auto speed = str(t, "maxspeed:boat");
  if (speed.empty() && (t.contains("waterway") || t.contains("water") ||
                        str(t, "leisure") == "marina" ||
                        str(t, "seamark:type") == "fairway"))
    speed = str(t, "maxspeed");
  int unit = 2;
  for (auto [suffix, code] : {pair{"km/h", 2}, {"kmh", 2}, {"knots", 4}, {"kn", 4}, {"mph", 3}})
    if (speed.ends_with(suffix)) {
      speed.resize(speed.size() - std::strlen(suffix));
      while (speed.ends_with(' '))
        speed.pop_back();
      unit = code;
      break;
    }
  if (auto n = number(speed); n && *n > 0 && c.part.empty()) {
    J value = {{"speedLimit", *n}, {"speedUnits", unit}};
    if (!k.starts_with("osea:") && bindings.at(k).contains("vesselSpeedLimit"))
      a["vesselSpeedLimit"] = J::array({value});
    else if (one(k, {"River", "Canal", "Tideway", "LockBasin", "osea:Waterway", "osea:TurningBasin"}))
      a["osea:vesselSpeedLimit"] = value;
  }
}
void components(const string &k, const J &t, bool b, vector<Component> &out) {
  if (k == "light")
    return lights(t, out);
  out.push_back({k, {}});
  auto &a = out.back().attrs;
  auto &inferred = out.back().inferred;
  auto &type = str(t, "seamark:type");
  string m = "seamark:" + type + ":";
  // A light type can sit on a node that also carries a buoy or beacon
  // attribute group. The mark reads its own group, not the light's.
  if (!prefix(t, m) ||
      (mark(k) && one(type, {"light", "light_minor", "light_major"})))
    for (auto &[n, kind] : policy.at("marks").items())
      if (markClass(t, n) == k && prefix(t, "seamark:" + n + ":")) {
        m = "seamark:" + n + ":";
        break;
      }
  // A beacon tagged with the attribute group of a buoy of its system, or a
  // buoy with that of a beacon, reads that group.
  if (mark(k) && !prefix(t, m))
    for (auto &[n, kind] : policy.at("marks").items())
      if (markFamily(kind.get<string>()) == markFamily(k) &&
          prefix(t, "seamark:" + n + ":")) {
        m = "seamark:" + n + ":";
        break;
      }
  // A mark typed with another system records that its class was derived.
  if (mark(k)) {
    auto group = m.substr(8, m.size() - 9);
    auto &marks = policy.at("marks");
    if (marks.contains(group) && marks.at(group) != k &&
        markClass(t, group) == k)
      inferred.push_back("class");
  }
  auto put = [&](const string &field, const string &val,
                 const map<string, int> &d) {
    auto it = d.find(val);
    if (it != d.end())
      a[field] = it->second;
  };
  if (k == "FortifiedStructure") {
    put("categoryOfFortifiedStructure",
        first(t, {"seamark:fortified_structure:category", "fortification_type",
                  "castle_type", "historic", "building"}),
        {{"castle", 1},
         {"fort", 2},
         {"fortress", 2},
         {"fortified_tower", 5},
         {"martello_tower", 5},
         {"redoubt", 6},
         {"rampart", 9}});
  }
  if (k == "Landmark")
    landmark(t, a);
  if (k == "AirportAirfield") {
    auto &category = str(t, "seamark:airport:category");
    put("categoryOfAirportAirfield", category,
        {{"civil_airport", 2},
         {"civil_heliport", 4},
         {"glider", 5},
         {"small_planes", 6},
         {"emergency", 8},
         {"search_and_rescue", 9}});
    if (str(t, "aerodrome:type") == "civil")
      a["categoryOfAirportAirfield"] = str(t, "aeroway") == "heliport" ? 4 : 2;
  }
  if (k == "Road")
    a["categoryOfRoad"] = roadClass(str(t, "highway"));
  if (k == "LandElevation")
    if (auto n = elevation(t))
      a["elevation"] = *n;
  if (k == "LandRegion" && cave(t))
    a["categoryOfLandRegion"] = 18;
  if (k == "LandRegion" && !a.contains("categoryOfLandRegion"))
    if (int region = landRegion(t))
      a["categoryOfLandRegion"] = region;
  if (k == "LandRegion" &&
      one(str(t, "natural"), {"sand", "mud", "shingle", "bare_rock", "rock",
                              "stone"}))
    a["natureOfSurface"] = codes(material(t), policy["bottom"]);
  if (k == "LandRegion" && beach(t)) {
    auto sediment = codes(first(t, {"surface", "beach"}), policy["bottom"]);
    if (!sediment.empty())
      a["natureOfSurface"] = sediment;
  }
  if (k == "SeabedArea")
    for (auto &n : codes(bottom(t).empty() ? material(t) : bottom(t),
                         policy["bottom"]))
      a["surfaceCharacteristics"].push_back({{"natureOfSurface", n}});
  if (k == "AnchorageArea") {
    static const J category = {{"deep_water", 2}, {"tanker", 3},
                               {"quarantine", 5}, {"small_craft", 7},
                               {"waiting", 14},   {"reported", 15}};
    auto values =
        codes(first(t, {"seamark:anchorage:category", "anchorage"}), category);
    if (!values.empty())
      a["categoryOfAnchorage"] = values;
  }
  if (k == "MooringArea") {
    static const J category = {
        {"small_craft", 1}, {"visitor", 2}, {"visitors", 2}, {"tanker", 3}};
    auto values = codes(first(t, {"seamark:mooring_area:category",
                                  "mooring_area", "mooring_field"}),
                        category);
    if (!values.empty())
      a["categoryOfMooringArea"] = values;
  }
  if (one(k, {"Wreck", "Obstruction", "UnderwaterAwashRock"})) {
    put("waterLevelEffect", str(t, m + "water_level"),
        {{"part-submerged", 1}, {"dry", 2}, {"submerged", 3}, {"covers", 4},
         {"awash", 5}, {"floating", 7}});
    if (auto n = number(str(t, m + "depth")))
      a["valueOfSounding"] = *n;
    if (!a.contains("waterLevelEffect") && covers(t))
      a["waterLevelEffect"] = 4;
  }
  if (k == "Wreck")
    put("categoryOfWreck", str(t, "seamark:wreck:category"),
        {{"non-dangerous", 1}, {"non_dangerous", 1}, {"dangerous", 2},
         {"distributed_remains", 3}, {"mast_showing", 4},
         {"hull_showing", 5}});
  if (k == "Obstruction") {
    put("categoryOfObstruction", str(t, "seamark:obstruction:category"),
        {{"stump", 1}, {"snag", 1}, {"wellhead", 2}, {"diffuser", 3},
         {"crib", 4}, {"fish_haven", 5}, {"foul_area", 6}, {"ice_boom", 8},
         {"ground_tackle", 9}, {"boom", 10}, {"wave_energy_device", 12},
         {"artificial_reef", 14}, {"turbine", 20}});
    if (!a.contains("categoryOfObstruction") && type != "obstruction") {
      if (one(str(t, "natural"), {"reef", "shoal"}))
        a["categoryOfObstruction"] = 6;
      else if (str(t, "wetland") == "mangrove")
        a["categoryOfObstruction"] = 23;
      else if (str(t, "barrier") == "floating_boom" ||
               str(t, "waterway") == "floating_barrier" ||
               str(t, "man_made") == "floating_barrier") {
        a["categoryOfObstruction"] = 10;
        a["waterLevelEffect"] = 7;
      }
    }
    if (one(str(t, "natural"), {"reef", "shoal"}))
      a["natureOfSurface"] = codes(material(t), policy["bottom"]);
    if (!a.contains("categoryOfObstruction") && type != "obstruction") {
      if (one(str(t, "man_made"), {"petroleum_well", "wellhead"}))
        a["categoryOfObstruction"] = 2;
      put("categoryOfObstruction", str(t, "generator:source"),
          {{"wave", 12}, {"tidal", 20}});
      if (!a.contains("waterLevelEffect") && a.contains("categoryOfObstruction") &&
          one(str(t, "location"), {"underwater", "submerged"}))
        a["waterLevelEffect"] = 3;
    }
  }
  // Depths are metres, as in the source. The plotter converts for display.
  if (k == "DepthContour")
    if (auto n = metres(first(t, {"seamark:depth_contour:depth",
                                  "seamark:depth_contour:value", "depth"})))
      a["valueOfDepthContour"] = *n;
  if (one(k, {"DepthArea", "DredgedArea", "HighConfidenceDepthArea"})) {
    if (auto n = metres(str(t, m + "minimum_depth")))
      a["depthRangeMinimumValue"] = *n;
    else if (auto swept = metres(str(t, "seamark:swept_area:depth")))
      a["depthRangeMinimumValue"] = *swept;
    if (auto n = metres(str(t, m + "maximum_depth")))
      a["depthRangeMaximumValue"] = *n;
  }
  if (k == "FogSignal")
    put("categoryOfFogSignal", str(t, "seamark:fog_signal:category"),
        {{"explosive", 1}, {"diaphone", 2}, {"siren", 3}, {"nautophone", 4},
         {"reed", 5}, {"tyfon", 6}, {"bell", 7}, {"whistle", 8}, {"gong", 9},
         {"horn", 10}});
  if (k == "NavigationLine")
    put("categoryOfNavigationLine", str(t, "seamark:navigation_line:category"),
        {{"clearing", 1}, {"transit", 2}, {"leading", 3}});
  if (k == "SignalStationTraffic")
    put("categoryOfSignalStationTraffic",
        str(t, "seamark:signal_station_traffic:category"),
        {{"port_control", 1}, {"port_entry_departure", 2},
         {"international_port_traffic", 3}, {"berthing", 4}, {"dock", 5},
         {"lock", 6}, {"flood_barrage", 7}, {"bridge_passage", 8},
         {"dredging", 9}, {"traffic_control_light", 10}});
  if (k == "SignalStationWarning") {
    put("categoryOfSignalStationWarning",
        str(t, "seamark:signal_station_warning:category"),
        {{"danger", 1}, {"maritime_obstruction", 2}, {"cable", 3},
         {"military", 4}, {"distress", 5}, {"weather", 6}, {"storm", 7},
         {"ice", 8}, {"time", 9}, {"tide", 10}, {"tidal_stream", 11},
         {"tide_gauge", 12}, {"tide_scale", 13}, {"diving", 14},
         {"water_level_gauge", 15}});
    if (!a.contains("categoryOfSignalStationWarning")) {
      if (enabled(t, "monitoring:tide_gauge") ||
          str(t, "man_made") == "tide_gauge" || type == "tide_gauge")
        a["categoryOfSignalStationWarning"] = 12;
      else if (enabled(t, "monitoring:water_level") || type == "waterway_gauge")
        a["categoryOfSignalStationWarning"] = 15;
    }
  }
  if (k == "WaterTurbulence")
    put("categoryOfWaterTurbulence",
        str(t, "seamark:water_turbulence:category"),
        {{"breakers", 1}, {"eddies", 2}, {"overfalls", 3}, {"tide_rips", 4},
         {"bombora", 5}});
  if (k == "Pile")
    put("categoryOfPile",
        first(t, {"seamark:pile:category", "seamark:mooring:category",
                  "man_made"}),
        {{"stake", 1}, {"post", type == "mooring" ? 8 : 3}, {"tripodal", 4},
         {"piling", 5}, {"area", 6}, {"pipe", 7}, {"mooring_post", 8}});
  if (k == "Dam")
    put("categoryOfDam", first(t, {"seamark:dam:category", "waterway"}),
        {{"weir", 1}, {"dam", 2}, {"flood_barrage", 3}});
  if (k == "Vegetation")
    put("categoryOfVegetation",
        first(t, {"seamark:vegetation:category", "wetland"}),
        {{"bush", 3}, {"deciduous", 4}, {"coniferous", 5}, {"wood", 6},
         {"reed", 11}, {"reeds", 11}, {"reedbed", 11}, {"tree", 13},
         {"palm", 16}});
  if (k == "IceArea")
    put("categoryOfIce", first(t, {"seamark:ice_area:category", "natural"}),
        {{"fast", 1}, {"fast_ice", 1}, {"glacier", 5}, {"polar", 8}});
  if (k == "OilBarrier")
    put("categoryOfOilBarrier", str(t, "seamark:oil_barrier:category"),
        {{"oil_retention", 1}, {"floating", 2}, {"floating_oil_barrier", 2}});
  if (k == "Checkpoint" &&
      (customs(t) || str(t, "seamark:checkpoint:category") == "custom" ||
       str(t, "seamark:checkpoint:category") == "customs"))
    a["categoryOfCheckpoint"] = 1;
  if (k == "ProductionStorageArea")
    if (int category = productionArea(t))
      a["categoryOfProductionArea"] = category;
  if (k == "CableSubmarine" || k == "CableOverhead") {
    put("categoryOfCable", str(t, m + "category"),
        {{"power", 1}, {"transmission", 3}, {"telecom", 10}, {"telephone", 10},
         {"telegraph", 10}, {"fibre_optic", 10}, {"optical", 10},
         {"mooring", 6}, {"junction", 9}});
    if (!a.contains("categoryOfCable")) {
      if (one(str(t, "power"), {"cable", "line", "minor_line"}))
        a["categoryOfCable"] = 1;
      else if (t.contains("communication") || t.contains("telecom"))
        a["categoryOfCable"] = 10;
    }
  }
  if (k == "AdministrationArea")
    if (auto &level = str(t, "admin_level"); !level.empty())
      a["jurisdiction"] = level == "2" ? 2 : 3;
  if (one(k, {"SlopeTopline", "SlopingGround"}))
    a["categoryOfSlope"] = 6;
  if (k == "Gate")
    put("categoryOfGate", first(t, {"seamark:gate:category", "waterway"}),
        {{"flood_barrage", 2}, {"caisson", 3}, {"lock", 4}, {"lock_gate", 4},
         {"dyke", 5}, {"sluice", 6}, {"sluice_gate", 6}});
  if (k == "OffshorePlatform")
    put("categoryOfOffshorePlatform", str(t, m + "category"),
        {{"oil", 1}, {"production", 2}, {"research", 3}, {"observation", 3},
         {"loading", 4}, {"single_anchor_leg", 5}, {"mooring", 6},
         {"artificial_island", 7}, {"fpso", 8}, {"accommodation", 9},
         {"nccb", 10}});
  if (k == "OffshoreProductionArea")
    put("categoryOfOffshoreProductionArea", str(t, m + "category"),
        {{"wind_farm", 1}, {"wave_farm", 2}, {"current_farm", 3},
         {"tank_farm", 4}, {"solar_farm", 6}});
  if (k == "OffshoreProductionArea" && type.empty())
    put("categoryOfOffshoreProductionArea", str(t, "plant:source"),
        {{"wind", 1}, {"wave", 2}, {"tidal", 3}, {"solar", 6}});
  if (k == "SiloTank")
    put("categoryOfSiloTank",
        first(t, {"seamark:tank:category", "seamark:silo:category", "man_made"}),
        {{"silo", 1}, {"tank", 2}, {"storage_tank", 2}, {"grain_elevator", 3},
         {"water_tower", 4}, {"gasometer", 2}});
  if (k == "PylonBridgeSupport")
    put("categoryOfPylon", str(t, m + "category"),
        {{"power", 1}, {"telephone", 2}, {"telecom", 2}, {"telegraph", 2},
         {"aerial", 3}, {"bridge", 4}, {"bridge_pylon", 4}, {"bridge_tower", 4},
         {"bridge_pier", 5}, {"pier", 5}});
  if (k == "FenceWall")
    put("categoryOfFence", str(t, m + "category"),
        {{"fence", 1}, {"hedge", 3}, {"wall", 4}});
  if (k == "RadioCallingInPoint") {
    put("trafficFlow", str(t, m + "traffic_flow"),
        {{"inbound", 1}, {"outbound", 2}, {"one-way", 3}, {"one_way", 3},
         {"two-way", 4}, {"two_way", 4}});
    if (auto n = number(str(t, m + "orientation")); n && *n >= 0 && *n <= 360)
      a["orientationValue"] = *n;
    if (auto &channel = str(t, m + "channel"); !channel.empty())
      a["communicationChannel"] = split(channel);
  }
  if (k == "VirtualAISAidToNavigation")
    put("virtualAISAidToNavigationType", str(t, m + "category"),
        {{"north_cardinal", 1}, {"east_cardinal", 2}, {"south_cardinal", 3},
         {"west_cardinal", 4}, {"port_lateral", b ? 7 : 5},
         {"starboard_lateral", b ? 8 : 6}, {"isolated_danger", 9},
         {"safe_water", 10}, {"special_purpose", 11}, {"wreck", 12},
         {"emergency_wreck", 12}});
  if (k == "Dolphin")
    put("categoryOfDolphin",
        first(t, {"seamark:dolphin:category", "seamark:mooring:category"}),
        {{"mooring_dolphin", 1},
         {"deviation_dolphin", 2},
         {"berthing_dolphin", 3},
         {"fender_dolphin", 4}});
  if (k == "FerryRoute")
    put("categoryOfFerry", first(t, {"seamark:ferry_route:category", "ferry"}),
        {{"free_moving", 1},
         {"cable", 2},
         {"chain", 2},
         {"ice", 3},
         {"high_speed", 5}});
  if (k == "SmallCraftFacility") {
    set<int> s;
    for (auto &code : codes(first(t, {"seamark:small_craft_facility:category",
                                      "seamark:small_craft_facility"}),
                            policy["craft"]))
      s.insert(code.get<int>());
    static const map<string, int> svc = {
        {"boatyard", 5},        {"boat_repair", 32},
        {"boat_lift", 3},       {"pump_out", 26},
        {"water_point", 12},    {"sanitary_dump_station", 26},
        {"drinking_water", 12}, {"charging_station", 14},
        {"slipway", 28},        {"boat_storage", 23},
        {"chandlery", 8},       {"ship_chandler", 8},
        {"boat_equipment", 8},  {"sailmaker", 4},
        {"boatbuilder", 5}};
    s.merge(harbourServices(t));
    for (auto key : {"waterway", "shop", "leisure", "amenity", "craft"})
      if (auto i = svc.find(str(t, key)); i != svc.end())
        s.insert(i->second);
    if (fuel(t))
      s.insert(13);
    if (enabled(t, "boat:repair"))
      s.insert(32);
    if (one(str(t, "crane:type"), {"ship_lift", "boat_lift", "travel_lift"}))
      s.insert(3);
    if (str(t, "leisure") == "sailing_club" || str(t, "club") == "sailing")
      s.insert(2);
    if (type == "bunker_station")
      s.insert(13);
    if (s.empty())
      a["categoryOfSmallCraftFacility"] = J::array({nullptr});
    else
      a["categoryOfSmallCraftFacility"] = s;
  }
  if (k == "HarbourFacility") {
    static const map<string, int> cats = {
        {"marina", 5},   {"yacht", 5}, {"fishing", 4},   {"ferry", 3},
        {"shipyard", 9}, {"naval", 6}, {"container", 10}};
    set<int> s;
    for (auto &category : split(first(t, {"seamark:harbour:category",
                                          "seamark:harbour_facility:category",
                                          "harbour", "harbor"})))
      if (cats.contains(category))
        s.insert(cats.at(category));
    if (str(t, "leisure") == "marina")
      s.insert(5);
    if (str(t, "amenity") == "ferry_terminal")
      s.insert(3);
    if (str(t, "military") == "naval_base")
      s.insert(6);
    if (str(t, "industrial") == "shipyard" || str(t, "man_made") == "shipyard")
      s.insert(9);
    if (s.empty())
      a["categoryOfHarbourFacility"] = J::array({nullptr});
    else
      a["categoryOfHarbourFacility"] = s;
    if (auto heard = channels(t); !heard.empty())
      a["communicationChannel"] = heard;
  }
  if (k == "MilitaryPracticeArea") {
    auto &category = first(t, {"seamark:military_area:category", "military"});
    put("categoryOfMilitaryPracticeArea", category,
        {{"torpedo", 2}, {"submarine", 3}, {"submarine_exercise", 3},
         {"firing", 4}, {"danger_area", 4}, {"range", 4}, {"firing_range", 4},
         {"mine_laying", 5}, {"mine-laying", 5}, {"small_arms", 6},
         {"small_arms_firing", 6}, {"shooting_range", 6}});
  }
  if (k == "DumpingGround")
    put("categoryOfDumpingGround", str(t, "seamark:dumping_ground:category"),
        {{"chemical", 2}, {"nuclear", 3}, {"explosives", 4}, {"spoil", 5},
         {"vessel", 6}, {"vessels", 6}});
  if (one(k, {"RestrictedArea", "MilitaryPracticeArea", "DumpingGround"})) {
    bool restricted = k == "RestrictedArea";
    auto text = first(
        t, {"seamark:restricted_area:category", "protection_title", "leisure"});
    for (char &ch : text)
      ch = ch == ' ' ? '_' : std::tolower((unsigned char)ch);
    if (restricted && ordnance(t) == k)
      a["categoryOfRestrictedArea"] = 14;
    else if (restricted)
      put("categoryOfRestrictedArea", text,
          {{"safety", 1}, {"offshore_safety", 1}, {"nature_reserve", 4},
           {"bird_sanctuary", 5}, {"game_reserve", 6}, {"seal_sanctuary", 7},
           {"degaussing", 8}, {"degaussing_range", 8}, {"military", 9},
           {"historic_wreck", 10}, {"navaid_safety", 12}, {"minefield", 14},
           {"swimming", 18}, {"swimming_area", 18}, {"waiting", 19}, {"research", 20},
           {"fish_sanctuary", 22}, {"ecological_reserve", 23}, {"no_wake", 24},
           {"swinging", 25}, {"essa", 27}, {"pssa", 28},
           {"coral_sanctuary", 31}, {"recreation", 32}});
    set<int> s;
    for (auto [key, code] : map<string, int>{{"anchoring", 1},
                                             {"anchorage", 1},
                                             {"fishing", 3},
                                             {"entry", 7},
                                             {"motorboat", 42}})
      if (str(t, key) == "no" && !t.contains(key + ":conditional"))
        s.insert(code);
    if (str(t, "seamark:type") == "no_anchoring" ||
        str(t, "no_anchoring") == "yes")
      s.insert(1);
    for (string key : {"anchorage", "anchoring"})
      if (str(t, key) == "restricted" && !t.contains(key + ":conditional"))
        s.insert(2);
    static const map<string, int> restrictions = {{"no_anchoring", 1},
                                                  {"anchoring_prohibited", 1},
                                                  {"restricted_anchoring", 2},
                                                  {"anchoring_restricted", 2},
                                                  {"no_fishing", 3},
                                                  {"fishing_prohibited", 3},
                                                  {"restricted_fishing", 4},
                                                  {"fishing_restricted", 4},
                                                  {"no_entry", 7},
                                                  {"entry_prohibited", 7},
                                                  {"restricted_entry", 8},
                                                  {"entry_restricted", 8},
                                                  {"no_trawling", 5},
                                                  {"restricted_trawling", 6},
                                                  {"no_dredging", 9},
                                                  {"restricted_dredging", 10},
                                                  {"no_diving", 11},
                                                  {"restricted_diving", 12},
                                                  {"no_wake", 13},
                                                  {"speed_restricted", 27}};
    for (string key :
         {"seamark:restricted_area:restriction",
          "seamark:military_area:restriction",
          "seamark:dumping_ground:restriction",
          "seamark:anchorage:restriction", "seamark:mooring_area:restriction"})
      for (auto &word : split(str(t, key)))
        if (restrictions.contains(word))
          s.insert(restrictions.at(word));
    if (t.contains("maxspeed:boat"))
      s.insert(27);
    // Only a restricted area allows this code or must state a restriction.
    if (!restricted)
      s.erase(42);
    if (!s.empty())
      a["restriction"] = s;
    else if (restricted)
      a["restriction"] = J::array({nullptr});
  }
  if (k == "ShorelineConstruction") {
    for (auto key : {"seamark:shoreline_construction:category", "man_made",
                     "waterway", "leisure"})
      if (policy["shore"].contains(str(t, key))) {
        a["categoryOfShorelineConstruction"] = policy["shore"][str(t, key)];
        break;
      }
  }
  if (mark(k) || k == "Daymark") {
    auto c = codes(str(t, m + "colour"), policy["colors"]);
    if (!c.empty())
      a["colour"] = c;
    auto &category = str(t, m + "category");
    auto &aids = policy.at("aids");
    auto &top = str(t, "seamark:topmark:shape");
    bool light = lit(t);
    // Fill a mandatory value the source leaves out from the mark's own
    // system. Record it so clients can tell it from a tagged value.
    auto derive = [&](const string &field, J value) {
      if (a.contains(field) || value.is_null() || value == 0 ||
          (value.is_array() && value.empty()) ||
          !bindings.at(k).contains(field))
        return;
      a[field] = std::move(value);
      inferred.push_back(field);
    };
    if (k.starts_with("Lateral")) {
      put("categoryOfLateralMark", category,
          {{"port", 1},
           {"starboard", 2},
           {"preferred_channel_starboard", 3},
           {"preferred_channel_port", 4}});
      auto signal = lateralLight(t);
      int cat = a.value("categoryOfLateralMark", 0);
      if (!cat)
        cat = lateralCategory(a.value("colour", J::array()), b);
      if (!cat)
        cat = top == "cylinder" ? 1 : top == "cone, point up" ? 2 : 0;
      if (!cat)
        cat = lateralCategory(signal, b);
      // CEVNI marks the right side of an inland fairway, its dangers and
      // harbour entrances red, as region A marks the port side, and the
      // left side green. Mappers read the side of a channel either way, so
      // the mark's own colours, topmark and light come first.
      static const map<string, int> cevni = {
          {"waterway_right", 1}, {"waterway_left", 2}, {"danger_right", 1},
          {"danger_left", 2},    {"harbour_right", 1}, {"harbour_left", 2}};
      if (!cat && cevni.contains(category))
        cat = cevni.at(category);
      derive("categoryOfLateralMark", cat);
      derive("colour", cat ? lateralColours(cat, b) : signal);
    }
    if (k.starts_with("Cardinal")) {
      put("categoryOfCardinalMark", category,
          {{"north", 1}, {"east", 2}, {"south", 3}, {"west", 4}});
      static const J bands = {{2, 6}, {2, 6, 2}, {6, 2}, {6, 2, 6}};
      static const map<string, int> tops = {{"2 cones up", 1},
                                            {"2 cones base together", 2},
                                            {"2 cones down", 3},
                                            {"2 cones point together", 4}};
      // The colour bands, the topmark and the quick light each state the
      // quadrant on their own.
      int byColour = 0, byTop = tops.contains(top) ? tops.at(top) : 0,
          byLight = 0;
      for (int i = 0; !byColour && i < 4; ++i)
        if (a.value("colour", J::array()) == bands[i])
          byColour = i + 1;
      auto ch = lightValue(t, "character");
      if (ch.starts_with("Q") || ch.starts_with("VQ") || ch.starts_with("UQ")) {
        auto group = lightValue(t, "group");
        byLight = group.empty()             ? 1
                  : group.starts_with("3") ? 2
                  : group.starts_with("6") ? 3
                  : group.starts_with("9") ? 4
                                           : 0;
      }
      int cat = a.value("categoryOfCardinalMark", 0);
      // Two signs that agree outweigh a tagged quadrant they contradict.
      for (int sign : {byColour, byTop, byLight})
        if (cat && sign && sign != cat &&
            (sign == byColour) + (sign == byTop) + (sign == byLight) >= 2) {
          a.erase("categoryOfCardinalMark");
          cat = sign;
        }
      if (!cat)
        cat = byColour ? byColour : byTop ? byTop : byLight;
      derive("categoryOfCardinalMark", cat);
      if (cat)
        derive("colour", bands[cat - 1]);
    }
    if (k.starts_with("IsolatedDanger"))
      derive("colour", J::array({2, 3, 2}));
    if (k.starts_with("SafeWater"))
      derive("colour", J::array({3, 1}));
    if (k.starts_with("SpecialPurpose")) {
      // Keep only the purposes the class allows: a buoy cannot be a leading
      // mark, nor a beacon an ODAS.
      auto &allowed = bindings.at(k).at("categoryOfSpecialPurposeMark")[2];
      J purpose = J::array();
      for (auto &code : codes(category, aids.at("specialPurpose")))
        if (std::ranges::find(allowed, code) != allowed.end())
          purpose.push_back(code);
      if (!purpose.empty())
        a["categoryOfSpecialPurposeMark"] = purpose;
      // A mark that states no purpose, or one S-101 cannot express, is a
      // mark with unknown purpose.
      derive("categoryOfSpecialPurposeMark", J::array({52}));
      derive("colour", J::array({6}));
    }
    if (k.starts_with("EmergencyWreckMarking"))
      derive("colour", J::array({5, 6}));
    if (k.ends_with("Buoy")) {
      put("buoyShape", str(t, m + "shape"),
          {{"conical", 1},
           {"can", 2},
           {"spherical", 3},
           {"pillar", 4},
           {"spar", 5},
           {"barrel", 6},
           {"super-buoy", 7},
           {"ice_buoy", 8},
           {"ice-buoy", 8}});
      auto family = k.substr(0, k.size() - 4);
      auto &shapes = aids.at("buoyShape");
      if (shapes.contains(family)) {
        int shape = shapes.at(family);
        int cat = a.value("categoryOfLateralMark", 0);
        if (light && !one(family, {"Mooring", "Installation"}))
          shape = aids.at("litBuoyShape");
        else if (family == "Lateral" && cat)
          shape = cat % 2 ? 2 : 1;
        else if (family == "SafeWater" && top == "sphere")
          shape = 4;
        derive("buoyShape", shape);
      }
    } else {
      put("beaconShape", str(t, m + "shape"),
          {{"stake", 1},
           {"pole", 1},
           {"perch", 1},
           {"post", 1},
           {"mast", 1},
           {"withy", 2},
           {"tower", 3},
           {"lattice", 4},
           {"pile", 5},
           {"cairn", 6},
           {"buoyant", 7}});
      // A beacon of unknown shape is a pile beacon, the commonest form for
      // lit and unlit marks alike. Its symbol shows the mark's colours,
      // which a stake does not.
      if (k.ends_with("Beacon"))
        derive("beaconShape", aids.at("beaconShape"));
    }
    if (k == "RadarTransponderBeacon")
      put("categoryOfRadarTransponderBeacon",
          str(t, "seamark:radar_transponder:category"),
          {{"ramark", 1}, {"racon", 2}, {"leading", 3}});
    auto &shape = str(t, "seamark:topmark:shape");
    if (policy["top"].contains(shape)) {
      a["topmark"]["topmarkDaymarkShape"] = policy["top"][shape];
      auto colors = codes(str(t, "seamark:topmark:colour"), policy["colors"]);
      if (!colors.empty())
        a["topmark"]["colour"] = colors;
    }
    // Cardinal, isolated danger and safe water marks carry the topmark
    // their system prescribes: two black cones set by quadrant, two black
    // spheres, or a red sphere.
    if (!prefix(t, "seamark:topmark:") && !prefix(t, "seamark:daymark:")) {
      int quadrant = a.value("categoryOfCardinalMark", 0), form = 0, paint = 2;
      if (k.starts_with("Cardinal") && quadrant)
        form = std::array{13, 11, 14, 10}[quadrant - 1];
      if (k.starts_with("IsolatedDanger"))
        form = 4;
      if (k.starts_with("SafeWater"))
        form = 3, paint = 3;
      if (form)
        derive("topmark", {{"colour", J::array({paint})},
                           {"topmarkDaymarkShape", form}});
    }
    if (k == "Daymark" && policy["top"].contains(str(t, m + "shape")))
      a["topmarkDaymarkShape"] = policy["top"][str(t, m + "shape")];
  }
  dimensions(k, t, a);
  if (k == "DistanceMark") {
    a["distanceMarkVisible"] = true;
    if (auto distance = waterwayDistance(t); !distance.is_null())
      a["measuredDistanceValue"] = distance;
  }
  if (k == "MooringBuoy" &&
      (enabled(t, "mooring:visitor") ||
       one(str(t, "mooring"), {"visitor", "visitors", "guest", "guests", "transient"})))
    a["visitorsMooring"] = true;
  if (k == "Berth") {
    static const J cargo = {{"bulk", 1},      {"container", 2}, {"containers", 2},
                            {"general", 3},   {"liquid", 4},    {"passengers", 5},
                            {"passenger", 5}, {"livestock", 6}, {"hazardous", 7},
                            {"dry_bulk", 10}, {"liquid_bulk", 11},
                            {"roro", 13},     {"vehicle", 13},  {"vehicles", 13}};
    if (auto values = codes(str(t, "cargo"), cargo); !values.empty())
      a["categoryOfCargo"] = values;
  }
  if (k == "RescueStation") {
    static const J category = {{"lifeboat", 1},           {"rocket", 2},
                               {"refuge_shipwrecked", 4}, {"refuge_intertidal", 5},
                               {"lifeboat_on_mooring", 6}, {"radio", 7},
                               {"first_aid", 8}};
    auto values = codes(str(t, "seamark:rescue_station:category"), category);
    if (values.empty() && str(t, "emergency") == "lifeboat_station")
      values.push_back(1);
    if (!values.empty())
      a["categoryOfRescueStation"] = values;
  }
  if (k == "osea:NoticeMark")
    if (auto signs = notices(t); !signs.empty())
      a["osea:notice"] = signs;
  if (k == "osea:CrewService")
    a["osea:service"] = crewService(t);
  if (k == "osea:SafetyEquipment")
    a["osea:safetyEquipment"] = safetyEquipment(t);
  if (k == "osea:WaterSportsArea")
    a["osea:waterSport"] = waterSports(t);
  if (k == "osea:LiveData")
    for (auto &[kind, link] : liveData(t)) {
      a["osea:liveData"].push_back(kind);
      a["onlineResource"].push_back({{"linkage", link}, {"headline", kind}});
    }
  // A closure for part of the year is its own area. It must not make the
  // year-round rules of the same object look seasonal.
  if (k == "RestrictedArea") {
    auto seasons = closures(t);
    bool bare = a.value("restriction", J()) == J::array({nullptr}) &&
                !a.contains("categoryOfRestrictedArea") && !reserve(t);
    if (bare && seasons.size() == 1) {
      a.update(seasons.front());
    } else {
      int n = 0;
      for (auto &season : seasons)
        out.push_back({"RestrictedArea", "closure" + std::to_string(++n), season});
    }
    return;
  }
  if (k == "Bridge") {
    if (t.contains("bridge:movable") || moving(t))
      a["openingBridge"] = moving(t);
    if (moving(t)) {
      J span = J::object();
      for (auto [state, name] :
           map<string, string>{{"open", "verticalClearanceOpen"},
                               {"closed", "verticalClearanceClosed"}})
        if (auto n = number(str(t, "seamark:bridge:clearance_height_" + state)))
          span[name]["verticalClearanceValue"] = *n;
      if (auto n = limit(t, {"seamark:bridge:clearance_width", "maxwidth:marine",
                             "maxwidth:boat"}))
        span["horizontalClearanceFixed"]["horizontalClearanceValue"] = *n;
      out.push_back({"SpanOpening", "", span});
    } else if (auto n =
                   number(first(t, {"seamark:bridge:clearance_height",
                                    "maxheight:marine", "maxheight:boat"}))) {
      J span = {{"verticalClearanceFixed", {{"verticalClearanceValue", *n}}}};
      if (auto wide = limit(t, {"seamark:bridge:clearance_width", "maxwidth:marine",
                                "maxwidth:boat"}))
        span["horizontalClearanceFixed"]["horizontalClearanceValue"] = *wide;
      out.push_back({"SpanFixed", "", span});
    }
  }
}
// OSM opening hours as S-101 schedules, one for each part of the year. Only
// the plain forms are read. Anything else stays text, so no hour is guessed.
vector<J> serviceHours(const string &text) {
  static const map<string, int> days = {{"Su", 1}, {"Mo", 2}, {"Tu", 3}, {"We", 4},
                                        {"Th", 5}, {"Fr", 6}, {"Sa", 7}};
  static const map<string, int> months = {
      {"Jan", 1}, {"Feb", 2}, {"Mar", 3}, {"Apr", 4},  {"May", 5},  {"Jun", 6},
      {"Jul", 7}, {"Aug", 8}, {"Sep", 9}, {"Oct", 10}, {"Nov", 11}, {"Dec", 12}};
  static const string M = "(?:Jan|Feb|Mar|Apr|May|Jun|Jul|Aug|Sep|Oct|Nov|Dec)",
                      D = "(?:Mo|Tu|We|Th|Fr|Sa|Su)", H = "\\d{1,2}:\\d{2}";
  static const std::regex rule(
      "^(?:(" + M + ")(?: (\\d{1,2}))? ?- ?(" + M + ")(?: (\\d{1,2}))?:? ?)?" +
      "(" + D + "(?:-" + D + ")?(?:, ?" + D + "(?:-" + D + ")?)*)? ?" +
      "(" + H + "-" + H + "(?:, ?" + H + "-" + H + ")*|24/7|00:00-24:00|off|closed)$");
  vector<pair<J, J>> seasons;
  size_t start = 0;
  for (bool more = true; more;) {
    auto end = text.find(';', start);
    more = end != string::npos;
    auto part = text.substr(start, more ? end - start : string::npos);
    start = end + 1;
    while (part.starts_with(' ')) part.erase(0, 1);
    while (part.ends_with(' ')) part.pop_back();
    if (part.empty() && !more && start > 1)
      break;
    std::smatch m;
    if (!std::regex_match(part, m, rule))
      return {};
    J season;
    if (m[1].matched) {
      auto date = [&](int month, const string &day) {
        return std::format("----{:02}{}", month,
                           day.empty() ? "--" : std::format("{:02}", std::stoi(day)));
      };
      season = {{"dateStart", date(months.at(m[1]), m[2])}, {"dateEnd", date(months.at(m[3]), m[4])}};
    }
    J hours = J::object();
    if (m[5].matched && !m[5].str().empty()) {
      vector<pair<int, int>> spans;
      std::istringstream list(m[5].str());
      for (string item; std::getline(list, item, ',');) {
        while (item.starts_with(' ')) item.erase(0, 1);
        int from = days.at(item.substr(0, 2));
        spans.push_back({from, item.size() > 2 ? days.at(item.substr(3, 2)) : from});
      }
      J week = J::array();
      if (spans.size() == 1 && spans[0].first != spans[0].second) {
        week = {spans[0].first, spans[0].second};
        hours["dayOfWeekIsRange"] = true;
      } else {
        for (auto [from, to] : spans)
          for (int day = from;; day = day % 7 + 1) {
            if (std::ranges::find(week, J(day)) == week.end())
              week.push_back(day);
            if (day == to)
              break;
          }
        hours["dayOfWeekIsRange"] = false;
      }
      hours["dayOfWeek"] = week;
    }
    const string when = m[6];
    const bool closed = one(when, {"off", "closed"});
    if (when.find('-') != string::npos && when != "00:00-24:00") {
      std::istringstream list(when);
      for (string item; std::getline(list, item, ',');) {
        while (item.starts_with(' ')) item.erase(0, 1);
        auto dash = item.find('-');
        for (auto [field, clock] : {pair{"timeOfDayStart", item.substr(0, dash)},
                                    {"timeOfDayEnd", item.substr(dash + 1)}}) {
          auto colon = clock.find(':');
          int hour = std::stoi(clock.substr(0, colon)), minute = std::stoi(clock.substr(colon + 1));
          if (hour > 24 || minute > 59 || (hour == 24 && minute))
            return {};
          hours[field].push_back(std::format("{:02}{:02}00", hour, minute));
        }
      }
    }
    J schedule = {{"categoryOfSchedule", closed ? 2 : 1},
                  {"timeIntervalsByDayOfWeek", J::array({hours})}};
    auto it = std::ranges::find(seasons, season, &pair<J, J>::first);
    if (it == seasons.end())
      it = seasons.emplace(it, season, J::array());
    // Days with the same category share one schedule.
    auto same = std::ranges::find_if(it->second, [&](auto &s) {
      return s["categoryOfSchedule"] == schedule["categoryOfSchedule"];
    });
    if (same == it->second.end())
      it->second.push_back(schedule);
    else
      (*same)["timeIntervalsByDayOfWeek"].push_back(hours);
  }
  vector<J> out;
  for (auto &[season, schedule] : seasons) {
    J a = {{"scheduleByDayOfWeek", schedule}};
    if (!season.is_null())
      a["periodicDateRange"] = J::array({season});
    out.push_back(a);
  }
  return out;
}
void contacts(Component &c, const J &t, const string &key) {
  if (!one(c.kind, {"SmallCraftFacility", "HarbourFacility", "RescueStation",
                    "CoastGuardStation", "LockBasin", "Gate", "Bridge", "Berth",
                    "MooringArea", "PilotBoardingPlace", "SignalStationTraffic",
                    "Checkpoint", "osea:Mooring", "osea:FuelLocation",
                    "osea:BoatCampsite", "osea:CrewService", "osea:DiveSite"}))
    return;
  auto inform = [&](const string &id, const char *type, J attributes) {
    c.attrs["osea:information"][id] = {{"type", type}, {"attributes", std::move(attributes)}};
    c.links.push_back({"AdditionalInformation", id});
  };
  J contact = J::object();
  if (auto heard = channels(t); !heard.empty())
    contact["communicationChannel"] = heard;
  if (auto &sign = first(t, {"call_sign", "seamark:radio_station:callsign"}); !sign.empty())
    contact["callSign"] = sign;
  for (auto n : {"phone", "contact:phone", "contact:mobile", "email", "contact:email"})
    if (t.contains(n))
      contact["telecommunications"].push_back(
          {{"telecommunicationIdentifier", t[n]}});
  for (auto n : {"website", "contact:website"})
    if (t.contains(n))
      contact["onlineResource"].push_back({{"linkage", t[n]}});
  if (!contact.empty())
    inform(key + "/ContactDetails", "ContactDetails", contact);
  auto &open = first(t, {"opening_hours", "service_times", "bridge:opening_hours", "lock:opening_hours"});
  if (open.empty())
    return;
  auto seasons = serviceHours(open);
  if (seasons.empty())
    seasons.push_back({{"information", J::array({{{"language", "und"}, {"text", open}}})},
                       {"osea:incomplete", J::array({"scheduleByDayOfWeek"})}});
  for (size_t i = 0; i < seasons.size(); ++i)
    inform(key + "/ServiceHours" + (i ? "/" + std::to_string(i + 1) : ""), "ServiceHours", seasons[i]);
}
int threshold(const Object &o, const string &k, bool &waterfront) {
  auto &t = o.tags;
  auto &place = str(t, "place");
  double width =
      111320 * std::max(o.box[3] - o.box[1],
                        (o.box[2] - o.box[0]) *
                            cos((o.box[1] + o.box[3]) * 0.00872664626));
  int base = 8;
  if (mark(k) || k.starts_with("Light"))
    base = 11;
  if (std::find(policy.at("hazards").begin(), policy.at("hazards").end(), k) !=
      policy.at("hazards").end())
    base = 10;
  if (one(k, {"HarbourFacility", "Landmark", "Fairway", "FerryRoute",
              "RestrictedArea"}))
    base = 12;
  if (k.starts_with("TrafficSeparation") || k.starts_with("Separation") ||
      k.starts_with("DeepWater") || k.starts_with("Recommended"))
    base = 15;
  int i = base +
          (o.density ? -std::min(4, o.density / 8 + int(o.rank > 4)) : 1) +
          (width > 600) + (width > 5000);
  auto tier = [&](std::initializer_list<int> edges) {
    return int(std::upper_bound(edges.begin(), edges.end(), width) -
               edges.begin());
  };
  if (k == "Building" && !t.contains("seamark:type")) {
    static constexpr int sizes[] = {4, 5, 6, 8, 9, 10, 11};
    i = sizes[tier({6, 10, 16, 30, 65, 130})];
    waterfront = true;
  } else if (named(t)) {
    if (place == "city")
      i = std::max(i, str(t, "capital") == "yes" ? 21 : 19);
    else if (place == "town")
      i = std::max(i, 17);
    else if (one(place, {"village", "suburb"}))
      i = std::max(i, 12);
    else if (one(place, {"hamlet", "locality", "neighbourhood", "quarter"}))
      i = std::max(i, 9);
    else if (one(place, {"ocean", "sea"}))
      i = std::max(i, 20);
    else if (k == "Lake")
      i = std::max(
          i, 12 + tier({250, 800, 2000, 5000, 15000, 30000, 80000, 120000}));
    else if (one(k, {"LandArea", "LandRegion", "SeaAreaNamedWaterArea",
                     "IslandGroup"})) {
      i = std::max(
          i, 9 + tier({100, 350, 800, 1800, 5000, 10000, 25000, 50000, 90000}));
      if (place == "island")
        i = std::max(i, 12);
      if (k == "IslandGroup" ||
          one(str(t, "natural"), {"cape", "bay", "strait", "headland"}))
        i = std::max(i, 13);
    } else if (one(k, {"River", "Canal", "Tideway"}))
      i = std::max(
          i, 9 + tier({150, 400, 1000, 2500, 6000, 15000, 40000, 100000}));
  }
  if (named(t)) {
    if (k == "LandArea" && island(t)) {
      bool small = place == "islet" || str(t, "natural") == "islet" ||
                   str(t, "landform") == "islet";
      i = std::max(i,
                   small ? 12 + tier({100, 350, 800, 1800})
                         : 15 + tier({1500, 5000, 10000, 30000, 60000, 90000}));
    }
    if (k == "IslandGroup")
      i = std::max(i, 19);
    if (k == "LandRegion" && cave(t))
      i = std::max(i, 10);
    if (k == "LandRegion" && beach(t))
      i = std::max(i, 11 + tier({300, 1200}));
    if (k == "SeaAreaNamedWaterArea" || k == "River" || k == "Canal" ||
        k == "Tideway")
      i = std::max(i, 12 + tier({1000, 3500, 10000, 25000, 60000, 120000}));
  }
  if (k == "LandElevation") {
    auto h = elevation(t).value_or(0);
    i = 8 + int(named(t)) + (h >= 50) + (h >= 200) + (h >= 500) + (h >= 1000) +
        (h >= 2000);
  }
  if (k == "Railway") {
    i = 7;
    waterfront = true;
  }
  if (k == "Road") {
    auto c = roadClass(str(t, "highway"));
    i = c <= 2 ? 8 : c == 3 ? 6 : 5;
    waterfront = true;
  }
  if (one(k, {"AnchorageArea", "MooringArea", "SeabedArea"})) {
    i = std::max(i, named(t) ? 12 : 10);
  }
  if (k == "RestrictedArea") {
    i = std::max(i, reserve(t) ? 14 : 12);
  }
  if (k == "MilitaryPracticeArea" || (!ordnance(t).empty() && k == ordnance(t)) ||
      (k == "DumpingGround" &&
       str(t, "seamark:dumping_ground:category") == "explosives"))
    i = std::max(i, 14);
  if (one(k, {"AirportAirfield", "FortifiedStructure"}) ||
      (k == "Landmark" && church(t))) {
    i = std::max(i, k == "AirportAirfield" ? 15 : 12);
  }
  if (k == "Runway")
    i = std::max(i, 11);
  if (one(k, {"UnderwaterAwashRock", "Wreck", "Obstruction", "osea:Shoal",
              "osea:CoastalRock", "Rapids"}))
    i = std::max(i, o.density >= 32 ? 8 : 9);
  if (k == "FerryRoute")
    i = std::min(i, o.rank < 2 ? 9 : 6);
  // Small signs and shore services wait for the scale of a berth plan.
  if (one(k, {"osea:NoticeMark", "DistanceMark"}))
    i = std::min(i, 6);
  if (ashore(k))
    i = k == "osea:LiveData" ? 6 : 4;
  if (k == "osea:Water")
    i = std::min(i, 7);
  if (o.reach >= 10 || str(t, "seamark:type") == "light_major")
    i = std::max(i, 15 + int(o.reach >= 20));
  if (o.approach) {
    i = std::max(i, o.approach);
  }
  // Limits run far offshore, where few other features give them context.
  static const map<string, int> limits = {
      {"ExclusiveEconomicZone", 23}, {"ContinentalShelfArea", 23},
      {"TerritorialSeaArea", 21},    {"ContiguousZone", 20},
      {"AdministrationArea", 16},    {"StraightTerritorialSeaBaseline", 16}};
  if (auto limit = limits.find(k); limit != limits.end())
    i = limit->second;
  return policy["ladder"].at(i).get<int>();
}
} // namespace

void visibility(vector<Object *> &objects, Box cell) {
  using Score = std::tuple<bool, double, bool, bool, string>;
  struct Neighbour {
    Object *o;
    double x, y;
    std::optional<Score> aid;
  };
  map<Cell, vector<Neighbour>> bins;
  double mx = 111320 * cos((cell[1] + cell[3]) * 0.00872664626);
  for (Object *o : objects) {
    // Shore services never crowd out navigational detail.
    if (std::ranges::all_of(o->roles, [](auto &r) { return r.kind == "Building" || ashore(r.kind); }))
      continue;
    auto &t = o->tags;
    bool light = false, special = false, aid = false;
    for (auto &role : o->roles) {
      auto &k = role.kind;
      light |= k == "light" || k.starts_with("Light");
      special |= k.starts_with("Cardinal") || k.starts_with("IsolatedDanger") ||
                 k.starts_with("SafeWater");
      aid |= mark(k) && k != "MooringBuoy";
    }
    for (auto &[k, v] : t.items())
      if (k.starts_with("seamark:light:") && k.ends_with(":range"))
        o->reach =
            std::max(o->reach, number(v.get_ref<const string &>()).value_or(0));
    Neighbour n{o, o->xy[0] * mx, o->xy[1] * 111320, {}};
    if ((light || aid) && dim(o->geometry.get()) == 0)
      n.aid = Score{str(t, "seamark:type") == "light_major", o->reach, light,
                    special, o->key};
    bins[{int(floor(n.x / 600)), int(floor(n.y / 600))}].push_back(n);
  }
  for (auto &[cellId, group] : bins)
    for (auto &n : group) {
      auto &o = *n.o;
      auto b = o.box;
      // A crossing feature's full anchor need not be in every worker's halo.
      if (dim(o.geometry.get()) > 0 && (b[0] <= cell[0] || b[1] <= cell[1] ||
                                        b[2] >= cell[2] || b[3] >= cell[3]))
        continue;
      int higher = 0;
      for (int i = -1; i <= 1; i++)
        for (int j = -1; j <= 1; j++) {
          auto it = bins.find({cellId[0] + i, cellId[1] + j});
          if (it == bins.end())
            continue;
          for (auto &other : it->second) {
            double dx = n.x - other.x, dy = n.y - other.y;
            if (other.o == &o || dx * dx + dy * dy > 360000)
              continue;
            ++o.density;
            o.rank += other.o->key < o.key;
            higher += n.aid && other.aid > n.aid;
          }
        }
      if (n.aid && higher < 3)
        o.approach = std::array{12, 10, 9}[higher];
    }
}
namespace {
// The light colour the IALA system gives a mark: white on cardinal,
// isolated danger and safe water marks, yellow on special marks, blue and
// yellow on emergency wreck marks, and the red or green of its body or
// side on lateral marks.
J markLight(const Component &c, const J &t, bool b) {
  auto family = markFamily(c.kind);
  if (one(family, {"Cardinal", "IsolatedDanger", "SafeWater"}))
    return J::array({1});
  // A light type on a special purpose group often stands on a tower the
  // import described as one. Its light keeps no assumed colour.
  if (family == "SpecialPurposeGeneral" &&
      !one(str(t, "seamark:type"), {"light", "light_minor", "light_major"}))
    return J::array({6});
  if (family == "EmergencyWreckMarking")
    return J::array({5, 6});
  if (family != "Lateral")
    return J::array();
  for (auto &colour : c.attrs.value("colour", J::array()))
    if (colour == 3 || colour == 4)
      return J::array({colour});
  if (int category = c.attrs.value("categoryOfLateralMark", 0))
    return J::array({lateralColours(category, b)[0]});
  return J::array();
}
} // namespace
vector<Feature> translate(const Object &o, J &rep) {
  const J buoy = plainBuoy(o.tags);
  auto &t = buoy.is_null() ? o.tags : buoy;
  vector<Component> parts;
  const auto &pointRoles = policy.at("pointRoles");
  const auto &areaRoles = policy.at("areaRoles");
  bool b = regionB(t, o.xy);
  for (auto &r : o.roles) {
    // Some OSM cable ways repeat their seamark tags on individual nodes.
    // The S-101 CableSubmarine portrayal accepts curves only. Preserve
    // node geometry and tags without implying a route through the point.
    auto point = pointRoles.find(r.kind);
    auto first = parts.size();
    if (point != pointRoles.end() && dim(o.geometry.get()) == 0)
      components(point->get_ref<const string &>(), t, b, parts);
    else if (areaRoles.contains(r.kind) && dim(o.geometry.get()) == 2)
      components(areaRoles.at(r.kind).get_ref<const string &>(), t, b, parts);
    else
      components(r.kind, t, b, parts);
    if (r.inferred && parts.size() > first)
      parts[first].inferred.insert(parts[first].inferred.begin(), "structure");
  }
  // A light on a mark that leaves its colour out shows the colour of the
  // mark's system.
  for (auto &c : parts)
    if (mark(c.kind)) {
      auto colour = markLight(c, t, b);
      if (!colour.empty())
        for (auto &l : parts)
          if (l.kind == "LightAllAround" && !l.attrs.contains("colour")) {
            l.attrs["colour"] = colour;
            l.inferred.push_back("colour");
          }
      break;
    }
  vector<Feature> features;
  bool plain = parts.size() == 1 && parts[0].kind == "Building" &&
               !prefix(t, "seamark:");
  J labels = plain ? J::array() : names(t);
  // A lighthouse without a name takes the one on its second mapping.
  bool borrowed = !plain && labels.empty() && o.twin;
  if (borrowed)
    labels = names(o.twin->tags);
  int scale = 0;
  set<string> mapped;
  for (auto &c : parts) {
    auto &k = c.kind;
    if (!labels.empty() &&
        !one(k, {"Building", "SpanFixed", "SpanOpening", "RadarReflector"}) &&
        (k.starts_with("osea:") || bindings.at(k).contains("featureName")))
      c.attrs["featureName"] = labels;
    if (borrowed && c.attrs.contains("featureName"))
      c.inferred.push_back("featureName");
    validate(k, c.attrs, rep);
    extras(c, t);
    J inferred = J::array();
    for (auto &field : c.inferred)
      if (one(field, {"structure", "class"}) || c.attrs.contains(field))
        inferred.push_back(field);
    if (!inferred.empty())
      c.attrs["osea:inferred"] = inferred;
    contacts(c, t, o.key);
    if (c.attrs.contains("osea:information"))
      for (auto &[id, info] : c.attrs["osea:information"].items())
        add(rep["mapped"], info["type"].get<string>());
    c.scale = threshold(o, k, c.waterfront);
    if (o.lakeScale && one(k, {"Lake", "SeaAreaNamedWaterArea", "osea:Water"}))
      c.scale = o.lakeScale;
    if (o.riverScale > 0 && one(k, {"River", "Canal"})) {
      c.scale = o.riverScale;
    }
    if (!ashore(k)) scale = std::max(scale, c.scale);
    string id = o.key + "/" + k + (c.part.empty() ? "" : "/" + c.part);
    features.push_back({&o, std::move(c), id, features.empty()});
  }
  for (auto &f : features) {
    auto &c = f.component;
    auto &k = c.kind;
    auto &a = c.attrs;
    // The parts of one object appear together, except that a service must not
    // show at the scale of the building it is in.
    if (!ashore(k)) c.scale = scale;
    a["scaleMinimum"] = c.scale;
    add(rep["families"], k);
    for (auto &[attr, v] : a.items()) {
      add(rep["mapped"], attr);
      mapped.insert(attr);
    }
    if (!f.primary) {
      auto &parent = features.front();
      auto &parentKind = parent.component.kind;
      string link = "osea:coLocated";
      if ((k.starts_with("Light") ||
           one(k, {"RadarReflector", "RadarTransponderBeacon", "Daymark",
                   "FogSignal", "PhysicalAISAidToNavigation"})) &&
          (mark(parentKind) ||
           one(parentKind, {"Landmark", "LightFloat", "LightVessel"})))
        link = "StructureEquipment";
      if (k.starts_with("Span") && parentKind == "Bridge")
        link = "BridgeAggregation";
      parent.component.links.push_back({link, f.id});
      c.links.push_back({link, parent.id});
    }
  }
  for (auto &[k, v] : o.tags.items()) {
    auto &val = v.get_ref<const string &>();
    bool unknown = one(val, {"", "?", "unknown"});
    bool direct = false;
    if (k == "seamark:type") {
      direct = policy["marks"].contains(val) ||
               one(val, {"light", "light_major", "light_minor"});
      unknown |= !direct;
    } else if (k == "name" || k == "seamark:name" || k.starts_with("name:") ||
               k == "bridge:name" || k == "lock_name" || k == "loc_name" ||
               one(k,
                   {"int_name", "official_name", "short_name", "alt_name"})) {
      direct = mapped.contains("featureName") &&
               std::ranges::any_of(labels, [&](auto &name) {
                 return str(name, "name") == val;
               });
    } else if (one(k, {"ele", "seamark:land_elevation:elevation"})) {
      direct = mapped.contains("elevation") &&
               val == first(t, {"ele", "seamark:land_elevation:elevation"});
      unknown |=
          !direct && parts.size() && std::ranges::any_of(features, [](auto &f) {
            return f.component.kind == "LandElevation";
          });
    } else if (k == "highway")
      direct = mapped.contains("categoryOfRoad");
    else if ((one(k,
                  {"seamark:seabed_area:surface", "seamark:seabed:surface",
                   "seamark:anchorage:surface", "seamark:mooring_area:surface",
                   "seamark:seabed_area:nature", "seabed:surface", "seabed",
                   "waterway:bottom", "bottom"}) &&
              val == bottom(t)) ||
             (k == "surface" && beach(t))) {
      direct = mapped.contains(k == "surface" ? "natureOfSurface"
                                              : "surfaceCharacteristics");
      for (auto &word : split(val))
        if (!policy["bottom"].contains(word))
          unknown = true;
    } else if (one(k, {"vhf", "phone", "contact:phone", "email",
                       "contact:email", "website", "contact:website"}))
      direct = mapped.contains("osea:information");
    else if (k == "maxheight:marine" || k == "maxheight:boat" ||
             k == "seamark:bridge:clearance_height")
      direct =
          mapped.contains("verticalClearanceFixed") && number(val).has_value();
    else if (k == "opening_hours")
      direct = mapped.contains("osea:information");
    else if (k == "mooring")
      direct = mapped.contains("osea:mooringPermission");
    else if (k == "fee")
      direct = mapped.contains("osea:fee");
    else if (k == "maxstay")
      direct = mapped.contains("osea:maximumStay");
    else if (one(k, {"distance", "seamark:distance_mark:distance"}))
      direct = mapped.contains("measuredDistanceValue");
    else if (k.starts_with("seamark:notice:") || k == "waterway:sign")
      direct = mapped.contains("osea:notice");
    else if (k == "seamark:topmark:shape")
      direct = mapped.contains("topmark");
    else if (k.starts_with("seamark:light:")) {
      if (k.ends_with(":range"))
        direct = number(val).has_value() &&
                 (mapped.contains("valueOfNominalRange") ||
                  mapped.contains("sectorCharacteristics"));
      if (k.ends_with(":character"))
        direct = policy["rhythm"].contains(val);
      if (k.ends_with(":colour"))
        direct = policy["colors"].contains(val);
      if (k.ends_with(":character") && !direct)
        unknown = true;
    }
    if (k.starts_with("seamark:") && k.ends_with(":colour"))
      for (auto &col : split(val))
        if (!policy["colors"].contains(col))
          unknown = true;
    if (unknown)
      add(rep["unknown"], k + "=" + val);
    add(rep["preserved"], k);
    add(rep[direct && !unknown ? "mappedSource" : "unmappedPreserved"], k);
  }
  return features;
}
} // namespace chart
