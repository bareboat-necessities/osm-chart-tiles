#!/usr/bin/env bash
# Prepare a dependency-complete regional supplement from a dated OSM planet
# PBF. Run where bulk snapshots and temporary disk are available.
set -euo pipefail
maritime_only=no
if [[ "${1:-}" == --maritime-only ]]; then maritime_only=yes; shift; fi
if (( $# != 3 )); then
    echo "usage: $0 [--maritime-only] SNAPSHOT.osm.pbf IMMUTABLE_HTTPS_URL OUTPUT_DIRECTORY" >&2
    exit 2
fi
planet=$(realpath "$1")
url=$2
out=$3
[[ $url == https://*.osm.pbf ]]
mkdir -p "$out"
out=$(realpath "$out")
work=$(mktemp -d "$out/.prepare.XXXXXXXX")
trap 'rm -r "$work"' EXIT
date=$(osmium fileinfo -g header.option.osmosis_replication_timestamp "$planet")
[[ $date =~ ^[0-9]{4}-[0-9]{2}-[0-9]{2}T ]]
# Keep the rectangle restriction separate from thematic selection; dependency
# completion must be evaluated against the original planet, including objects
# crossing the rectangle. Recover relation members from the planet below.
osmium extract --bbox -45,15,75,75 --strategy complete_ways \
    --overwrite "$planet" -o "$work/region.osm.pbf"
tags=("nwr/seamark:*" nwr/route=ferry,shipping,ship nwr/submarine=yes
      nwr/man_made=offshore_platform,wreck,lighthouse,beacon,buoy
      nwr/location=offshore nwr/maritime=yes nwr/boundary=marine_protected_area)
if [[ $maritime_only == no ]]; then
    tags+=(nwr/waterway=river,canal,stream,fairway,lock_gate,riverbank,dock,tidal_channel,basin
           nwr/natural=water nwr/water nwr/landuse=reservoir,basin
           nwr/leisure=marina,slipway nwr/boat=yes,designated,permissive
           nwr/motorboat=yes,designated,permissive nwr/ship=yes,designated,permissive
           nwr/canoe=yes,designated,permissive)
fi
osmium tags-filter "$work/region.osm.pbf" "${tags[@]}" -o "$work/filtered.osm.pbf"
# Recover recursive member dependencies from the original planet instead of
# accepting a partially clipped relation from the geographic extract.
osmium getid -r -I "$work/filtered.osm.pbf" "$planet" -o "$work/complete.osm.pbf"
osmium cat "$work/complete.osm.pbf" --clean=uid --clean=user --clean=changeset \
    --output-header=osmosis_replication_timestamp="$date" -o "$work/supplement.osm.pbf"
osmium check-refs -r "$work/supplement.osm.pbf"
"${OSEA_TRANSLATE:-./osea-translate}" discover "$work/supplement.osm.pbf" "$work/evidence.json"
jq --arg url "$url" --arg mode "$maritime_only" '
    .url=$url | if $mode=="yes" then .cells|=map(select(.[1]>=2)) else . end
' "$work/evidence.json" > "$work/supplemental.json"
mv "$work/supplement.osm.pbf" "$out/supplement.osm.pbf"
mv "$work/supplemental.json" "$out/supplemental.json"
