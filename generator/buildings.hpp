// Copyright (c) 2026 Mikhail Grushinskiy
#pragma once
#include "native.hpp"

namespace chart {

inline bool buildingFootprint(const J &tags) {
  return !one(str(tags, "building"),
              {"", "no", "construction", "roof", "ruins", "demolished"});
}

// Only explicit OSM classifications qualify. Never infer a use from a
// name, address, operator or proximity to a point of interest.
inline bool protectedUse(const string &key, const string &value) {
  if (one(key, {"building", "building:use", "amenity"}))
    return one(value, {
        "tower", "water_tower", "communication_tower", "observation_tower",
        "communications_tower", "airport_terminal", "station",
        "museum", "gallery", "art_gallery", "church", "cathedral", "chapel",
        "basilica", "mosque", "synagogue", "temple", "gurdwara", "shrine",
        "pagoda", "monastery", "place_of_worship", "lighthouse", "windmill",
        "watermill", "observatory", "planetarium", "lifeboat_station",
        "hospital", "cemetery",
        "grave_yard", "monument", "palace", "castle", "fort", "fortress",
        "fortification", "townhall", "town_hall", "theatre", "theater",
        "post_office", "customs", "border_control", "border_patrol",
        "immigration", "police", "bank", "school", "library", "fire_station",
        "stadium", "concert_hall", "philharmonic", "college", "campus",
        "university", "subway_station", "train_station", "railway_station",
        "bus_station", "ferry_terminal", "transportation", "transport_hub",
        "port", "harbour", "bridge", "exhibition_centre", "exhibition_center",
        "visitor_centre", "visitor_center", "tourist_information", "airport",
        "federal_government", "parliament", "congress", "courthouse",
        "court_house", "prison", "jail", "detention_centre"});
  if (key == "historic")
    return one(value, {"church", "chapel", "cathedral", "monument", "palace",
                       "castle", "fort", "fortress", "fortification", "manor",
                       "monastery", "tower", "city_gate", "lighthouse",
                       "windmill", "watermill"});
  if (key == "tourism")
    return one(value, {"attraction", "museum", "gallery", "art_gallery",
                       "visitor_centre", "information_office"});
  if (key == "information")
    return one(value, {"office", "visitor_centre", "visitor_center"});
  if (key == "landuse") return one(value, {"cemetery", "education", "port"});
  if (key == "healthcare") return value == "hospital";
  if (key == "leisure") return value == "stadium";
  if (key == "theatre:type") return one(value, {"concert_hall", "philharmonic"});
  if (key == "theatre:genre") return value == "philharmonic";
  if (key == "railway") return one(value, {"station", "halt"});
  if (key == "station") return value == "subway";
  if (key == "public_transport") return value == "station";
  if (key == "aeroway") return one(value, {"aerodrome", "terminal", "hangar", "tower"});
  if (key == "emergency")
    return one(value, {"marine_rescue", "lifeboat_station", "water_rescue",
                       "coastguard", "coast_guard"});
  if (key == "man_made")
    return one(value, {"lighthouse", "windmill", "watermill", "observatory",
                       "bridge", "monument", "tower", "water_tower",
                       "communications_tower", "communication_tower"});
  if (key == "industrial" || key == "commercial") return value == "port";
  if (key == "barrier") return value == "border_control";
  if (one(key, {"government", "office"}))
    return one(value, {"customs", "border_control", "border_patrol",
                       "immigration", "police", "parliament", "congress",
                       "legislative", "court", "federal", "national", "border"});
  return false;
}

inline bool protectedTag(const J &tags, const string &key) {
  const auto &value = str(tags, key);
  if (key == "admin_level" && value == "2")
    return str(tags, "office") == "government" ||
           str(tags, "building") == "government";
  return protectedUse(key, value) ||
         (key == "government:level" && str(tags, "office") == "government" &&
          one(value, {"national", "federal"}));
}

inline bool protectedBuilding(const J &tags) {
  for (auto &[key, value] : tags.items())
    if (protectedTag(tags, key)) return true;
  return false;
}
} // namespace chart
