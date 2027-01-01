#!/usr/bin/env bash
# Copyright (c) 2026 Mikhail Grushinskiy
# Prepare a dependency-complete regional supplement from a dated OSM planet
# PBF. Run where bulk snapshots and temporary disk are available.
set -euo pipefail
maritime_only=no
preclipped=no
omit_relations=no
while [[ "${1:-}" == --* ]]; do
    case $1 in
        --maritime-only) maritime_only=yes ;;
        --preclipped) preclipped=yes ;;
        --omit-relations) omit_relations=yes ;;
        *) echo "unknown option: $1" >&2; exit 2 ;;
    esac
    shift
done
if (( $# != 3 )); then
    echo "usage: $0 [--maritime-only] [--preclipped] [--omit-relations] SNAPSHOT.osm.pbf IMMUTABLE_HTTPS_URL OUTPUT_DIRECTORY" >&2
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
if [[ $preclipped == yes ]]; then
    # The caller must have verified that this dependency-complete input is
    # wholly inside the public envelope. Avoid a redundant high-memory clip.
    ln "$planet" "$work/region.osm.pbf"
else
    osmium extract --bbox -45,15,75,75 --strategy complete_ways \
        --overwrite "$planet" -o "$work/region.osm.pbf"
fi
tags=("nwr/seamark:*" nwr/route=ferry,shipping,ship nwr/submarine=yes
      nwr/man_made=offshore_platform,wreck,lighthouse,beacon,buoy
      nwr/location=offshore nwr/maritime=yes nwr/boundary=marine_protected_area)
if [[ $maritime_only == no ]]; then
    tags+=(nwr/waterway=river,canal,stream,fairway,lock_gate,riverbank,dock,tidal_channel,basin
           nwr/natural=water nwr/water nwr/landuse=reservoir,basin
           nwr/leisure=marina,slipway nwr/boat=yes,designated,permissive
           nwr/motorboat=yes,designated,permissive nwr/ship=yes,designated,permissive
           nwr/route=waterway,motorboat,fairway nwr/sailboat=yes,designated,permissive nwr/CEMT)
fi
# Keep only directly matched objects in this pass. Recursive dependencies are
# recovered from the original snapshot below, which avoids holding every
# referenced regional node in memory twice.
osmium tags-filter --omit-referenced "$work/region.osm.pbf" "${tags[@]}" \
    -o "$work/filtered.osm.pbf"
if [[ $omit_relations == yes ]]; then
    # A bounded provider can omit members of relations crossing its border.
    # Retain complete tagged nodes and ways, then recover every way node below.
    # The manifest records this conservative thematic restriction.
    osmium cat --object-type node --object-type way "$work/filtered.osm.pbf" \
        -o "$work/candidates.osm.pbf"
else
    ln "$work/filtered.osm.pbf" "$work/candidates.osm.pbf"
fi
# Recover recursive member dependencies from the original planet instead of
# accepting a partially clipped relation from the geographic extract.
osmium getid -r -I "$work/candidates.osm.pbf" "$planet" -o "$work/complete.osm.pbf"
osmium cat "$work/complete.osm.pbf" --clean=uid --clean=user --clean=changeset \
    --output-header=osmosis_replication_timestamp="$date" -o "$work/supplement.osm.pbf"
osmium check-refs -r "$work/supplement.osm.pbf"
"${OSEA_TRANSLATE:-./osea-translate}" discover "$work/supplement.osm.pbf" "$work/evidence.json"
jq --arg url "$url" --arg mode "$maritime_only" --arg omitted "$omit_relations" '
    .url=$url |
    if $mode=="yes" then .cells|=map(select(.[1]>=2)) else . end |
    if $omitted=="yes" then .selection.relations=false else . end
' "$work/evidence.json" > "$work/supplemental.json"
mv "$work/supplement.osm.pbf" "$out/supplement.osm.pbf"
mv "$work/supplemental.json" "$out/supplemental.json"
