#!/usr/bin/env bash
# Copyright (c) 2026 Mikhail Grushinskiy
# Optional maintainer command. The normal build reads the checked-in .inc.
# Run at the repository root with GDAL's ogr2ogr, jq and the geography cache.
source tools/sources.sh
cache=${1:-cache/geography}
url=$(jq -er .cities.url "$config/geography.json")
hash=$(jq -er .cities.sha256 "$config/geography.json")
mkdir -p "$cache"
file=$(realpath "$cache")/${url##*/}
fetch "$url" "$file" "$hash" 16777216
cat <<'HEADER'
// Copyright (c) 2026 Mikhail Grushinskiy
#pragma once
#include <string_view>
#include <utility>

// Natural Earth populated places, pinned by config/geography.json.
// Regenerate with bash tools/dense-cities.sh. Sorted by country and name.
namespace chart {
struct DenseCity {
  std::string_view country, name;
  double lon, lat;
  int radiusKm;
};
inline constexpr DenseCity denseCities[] = {
HEADER
# Keep cities whose radius intersects at least one planned public detail
# cell. Grid runs are [south, west, east) in quarter-degree units.
ogr2ogr -f GeoJSON -spat -30 30 60 75 /vsistdout/ "/vsizip/$file" |
jq -er --slurpfile coast "$config/coast-grid.json" --slurpfile inland "$config/inland-grid.json" '
    def key($x;$y): "\($x),\($y)";
    def squared: . * .;
    def distance($p;$cell): ([0, $cell/4-$p, $p-($cell+1)/4] | max);
    INDEX(($coast[0], $inland[0]).coverage[][1][] | . as [$y,$start,$end] |
        range($start;$end) as $x |
        select($x>=-120 and $x<240 and $y>=120 and $y<300) | key($x;$y); .) as $grid |
    [.features[].properties |
     select(.pop_max>=25000 or .adm0cap==1) |
     .longitude as $lon | .latitude as $lat |
     (if .pop_max>=1000000 then 12 elif .pop_max>=200000 then 8 else 5 end) as $km |
     ($lon*4|floor) as $cx | ($lat*4|floor) as $cy |
     (111.32 * ($lat * 0.01745329252 | cos)) as $dx |
     select(any(range($cx-2;$cx+3) as $x | range($cy-1;$cy+2) as $y |
        select($grid[key($x;$y)] != null) |
        ((distance($lon;$x)*$dx | squared) + (distance($lat;$y)*111.32 | squared));
        . <= ($km | squared))) |
     [.adm0_a3,.name,$lon,$lat,$km]] | sort |
    if length==0 then error("No city centres") else
      (.[] | "    {" + (map(@json) | join(", ")) + "},")
    end'

cat <<'FOOTER'
};
static_assert([] {
  const DenseCity *prev = nullptr;
  for (auto &city : denseCities) {
    if (city.country.size() != 3 || city.name.empty() || city.lon < -30 ||
        city.lon >= 60 || city.lat < 30 || city.lat >= 75 ||
        city.radiusKm <= 0 || city.radiusKm > 20)
      return false;
    if (prev && std::pair{city.country, city.name} <=
                    std::pair{prev->country, prev->name})
      return false;
    prev = &city;
  }
  return prev != nullptr;
}(), "invalid or duplicate city in dense_cities.inc");
} // namespace chart
FOOTER
