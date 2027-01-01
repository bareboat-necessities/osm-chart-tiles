#!/usr/bin/env bash
# Copyright (c) 2026 Mikhail Grushinskiy
# Acquire and freeze upstream inputs. The translator only consumes local locks.
set -euo pipefail
config=${OSEA_CONFIG:-config}
exe=${OSEA_TRANSLATE:-./osea-translate}
hash_file() { sha256sum -- "$1" | cut -d' ' -f1; }
# A mirror can refuse connections for minutes, so keep trying for
# OSEA_FETCH_WINDOW seconds. Waits start at OSEA_FETCH_WAIT and double to two
# minutes, and a transfer that stalls below 1 KB/s for two minutes is abandoned.
# A client error other than 408 or 429, or a file over the size limit, will not
# change, so it fails now. The loop stays in fetch because tools/bands.sh exports
# only fetch and hash_file to its parallel shells.
fetch() {
    local url=$1 file=$2 expected=${3:-} limit=${4:-943718400} status code start=$SECONDS
    local wait=${OSEA_FETCH_WAIT:-30} window=${OSEA_FETCH_WINDOW:-900}
    if [[ ! -f $file || -z $expected ]]; then
        until status=$(curl -fLsS --proto '=https' --connect-timeout 20 --retry 3 --retry-connrefused \
            --retry-max-time 180 --max-time 7200 --speed-limit 1024 --speed-time 120 \
            --max-filesize "$limit" -w '%{http_code}' \
            -A 'osm-chart-tiles/1.0 (+https://github.com/bareboat-necessities/osm-chart-tiles)' \
            -o "$file.part" "$url") && [[ -s $file.part ]]; do
            # A server can also answer 200 with no data. Retry that too.
            code=$?
            if [[ $status == 4?? && $status != 408 && $status != 429 ]]; then
                echo "Download of $url returned HTTP $status" >&2; return 1
            fi
            if (( code == 63 )); then echo "Download of $url exceeds $limit bytes" >&2; return 1; fi
            if (( SECONDS - start + wait > window )); then
                echo "Download of $url still failing after $((SECONDS - start)) s" >&2; return 1
            fi
            echo "Download of $url failed; retrying in $wait s" >&2
            sleep "$wait"
            wait=$(( wait * 2 > 120 ? 120 : wait * 2 ))
        done
        if [[ -n $expected && $(hash_file "$file.part") != "$expected" ]]; then
            echo "Input hash mismatch for $url" >&2; return 1
        fi
        mv "$file.part" "$file"
    elif [[ $(hash_file "$file") != "$expected" ]]; then
        echo "Corrupt cached source $file" >&2; return 1
    fi
}
surface() {
    local cache=$1 c=$config/basemap.json spec url path file
    mkdir -p "$cache/shp"
    fetch "$(jq -r .url "$c")" "$cache/cat.xml" "$(jq -r .sha256 "$c")"
    while read -r spec; do
        url=$(jq -r .url <<< "$spec")
        grep -Fq "$url" "$cache/cat.xml"
        local sums
        sums=$(jq -r '.components|to_entries[]|.value+"  "+.key' <<< "$spec")
        if (cd "$cache/shp" && sha256sum -c --status <<< "$sums") 2>/dev/null; then continue; fi
        path=$cache/${url##*/}
        fetch "$url" "$path" "$(jq -r .sha256 <<< "$spec")"
        local tmp
        tmp=$(mktemp -d "$cache/unpack.XXXXXXXX")
        tar --no-same-owner --no-same-permissions -xJf "$path" -C "$tmp"
        for file in $(jq -r '.components|keys[]' <<< "$spec"); do
            cp "$(find "$tmp" -type f -name "$file" -print -quit)" "$cache/shp/$file"
        done
        rm -r "$tmp"
        (cd "$cache/shp" && sha256sum -c --status <<< "$sums")
    done < <(jq -c --arg mode "${2:-all}" '.levels | if $mode=="broad" then [.low,.medium,.high] else . end | .[]' "$c")
}
geography() {
    local dir=$1/geography url sha
    mkdir -p "$dir"
    while read -r url sha; do
        fetch "$url" "$dir/${url##*/}" "$sha" 16777216
    done < <(jq -r '.[] | [.url,.sha256] | @tsv' "$config/geography.json")
}
freeze() {
    local cache=$1 out=$2 name=$3 refresh=$4 filter
    local lock=$cache/lock.json region item url file i=0 old date sha source final stamp target
    local primary=()
    region=$(jq -ce --arg k "$name" '.regions[$k] // error("unknown region")' "$config/europe.json")
    [[ -f $lock ]] || echo '{}' > "$lock"
    while read -r item; do
        filter=$(jq -er 'if has("filter") then .filter else "" end' <<< "$item") || return 1
        if [[ -n $filter && $filter != relation-member-subset ]]; then
            echo "Unknown OSM input filter for $name: $filter" >&2
            return 1
        fi
        if [[ $refresh == yes ]]; then
            # A new snapshot changes the bytes but keeps the input's role and filter.
            item=$(jq -c 'if (.refreshUrl//.origin) then
                .url=(.refreshUrl//.origin) | .archive=true | del(.refreshUrl,.origin,.date,.bytes,.sha256)
                else . end' <<< "$item")
        fi
        url=$(jq -er .url <<< "$item")
        file=$name$i.osm
        if [[ $url == *.pbf || $url == *.osm.gz ]]; then file=${url##*/}; fi
        old=$(jq -c --arg k "$name" --arg url "$url" --argjson i "$i" '.[$k].inputs[$i]|select(.url==$url)' "$lock")
        if [[ $refresh == no && -n $old ]]; then
            item=$(jq -c --argjson old "$old" '.+{date:$old.date,sha256:($old.sourceSha256//$old.sha256)}' <<< "$item")
        fi
        source=$cache/$file
        fetch "$url" "$source" "$(jq -r '.sha256//empty' <<< "$item")" "$(jq -r '.bytes//943718400' <<< "$item")"
        sha=$(hash_file "$source")
        date=$(date -ur "$source" +%FT%TZ)
        item=$(jq -c --arg f "$file" --arg h "$sha" --arg d "$date" '.+{file:$f,sha256:$h,date:(.date//$d)}' <<< "$item")
        if ! jq -e '.referencesOnly' <<< "$item" >/dev/null; then primary+=("$source"); fi
        if [[ -n $filter ]] || jq -e '.archive or (.url|startswith("https://api.openstreetmap.org/"))' <<< "$item" >/dev/null; then
            if [[ $source == *.pbf ]]; then
                stamp=$(osmium fileinfo -g header.option.osmosis_replication_timestamp "$source")
                item=$(jq -c --arg d "$stamp" '.sourceDate=$d' <<< "$item")
            fi
            if [[ $filter == relation-member-subset ]]; then
                "$exe" seeds "${primary[@]}" > "$cache/$name.ids"
                target=$cache/$name-references.osm.pbf
                if [[ -s $cache/$name.ids ]]; then
                    # Exit 1 can mean that a city extract lacks referenced
                    # members. Accept only a completed copy reporting that case.
                    local log=$cache/$name.getid.log
                    if osmium getid -v -r -i "$cache/$name.ids" "$source" -O -o "$target" 2> "$log"; then
                        :
                    else
                        local status=$?
                        cat "$log" >&2
                        [[ $status == 1 ]] && grep -q 'Did not find [0-9].*object' "$log" && grep -q 'Done\.$' "$log" || return 1
                        item=$(jq -c '.incompleteReferenceSource=true' <<< "$item")
                    fi
                else
                    echo '<osm version="0.6"/>' | osmium cat -F osm - -O -o "$target"
                fi
                osmium cat -t relation -f opl "$target" | cut -d' ' -f1 > "$cache/$name.actual"
                local matches
                matches=$(grep -Fxc -f "$cache/$name.ids" "$cache/$name.actual" || true)
                item=$(jq -c --arg f "${target##*/}" --arg h "$(hash_file "$target")" \
                    --argjson b "$(stat -c%s "$source")" --argjson n "$(wc -l < "$cache/$name.ids")" \
                    --argjson m "$matches" '.+{seedRelations:$n,matchedRelations:$m,sourceFile:.file,sourceSha256:.sha256,sourceBytes:$b,file:$f,sha256:$h}' <<< "$item")
                source=$target
            fi
            osmium cat "$source" --clean=uid --clean=user --clean=changeset -O -o "$out/current.osm.pbf"
            final=$(hash_file "$out/current.osm.pbf").osm.pbf
            mv "$out/current.osm.pbf" "$out/$final"
            item=$(jq -c --arg k "$final" '.snapshot=$k' <<< "$item")
        fi
        region=$(jq -c --argjson i "$i" --argjson v "$item" '.inputs[$i]=$v' <<< "$region")
        i=$((i+1))
    done < <(jq -c '.inputs[]' <<< "$region")
    echo "$region" > "$cache/$name.lock.json"
    jq --arg k "$name" --argjson r "$region" '.[$k]=$r' "$lock" > "$lock.part"
    mv "$lock.part" "$lock"
}
restore() {
    local dir=$1 cache=$2 name h item url
    "$exe" validate "$dir/catalog.json"
    mkdir -p "$cache"
    jq -e '.sources|if all(.[];.inputs!=null) then . else error("requires window catalog") end' "$dir/catalog.json" > "$cache/lock.json.part"
    while read -r item; do
        name=$(jq -er '.snapshot//.file' <<< "$item")
        [[ $name =~ ^[a-zA-Z0-9_-][a-zA-Z0-9_.-]*$ ]]
        if jq -e '.snapshot' <<< "$item" >/dev/null; then
            h=$(hash_file "$dir/$name")
            [[ $name == "$h.osm.pbf" ]]
            cp "$dir/$name" "$cache/$name"
        else
            url=$(jq -er .url <<< "$item")
            fetch "$url" "$cache/$name" "$(jq -er .sha256 <<< "$item")"
        fi
    done < <(jq -c '.[].inputs[]' "$cache/lock.json.part")
    jq '.[].inputs[] |= if .snapshot then .file=.snapshot|.sha256=(.snapshot|split(".")[0]) else . end' "$cache/lock.json.part" > "$cache/lock.json.new"
    mv "$cache/lock.json.new" "$cache/lock.json"
}
if [[ ${BASH_SOURCE[0]} == "$0" ]]; then
    case "$1" in
        surface) surface "$2" ;;
        depth) fetch "$2" "$3" "" 5368709120 ;;
        geography) geography "$2" ;;
        extract)
            expected=$(jq -r --arg name "$3" 'if .supplemental.name==$name then .supplemental.sha256 else "" end' "$2")
            fetch "$(jq -er --arg name "$3" '.sources[$name]' "$2")" "$4" "$expected" 5368709120 ;;
        restore) restore "$2" "$3" ;;
        grid)
            mkdir -p "$3"
            fetch "$(jq -r .index "$config/coast.json")" "$3/geofabrik.json" "" 25165824
            if [[ $2 == coast ]]; then surface "$3"; elif [[ $2 == inland ]]; then
                for key in rivers_lake_centerlines lakes; do
                    fetch "$(jq -r .selection.base "$config/inland.json")$key.zip" "$3/$key.zip" "$(jq -r --arg k "$key" '.selection[$k]' "$config/inland.json")"
                done
            fi
            "$exe" grid "$2" "$3" "$4" "${@:5}" ;;
        freeze)
            cache=$2; out=$3; shift 3
            mkdir -p "$cache" "$out"
            surface "$cache"
            regions=(); refresh=no
            for arg in "$@"; do
                case $arg in
                    --refresh) refresh=yes ;;
                    --bathymetry) c=$config/etopo.json
                        fetch "$(jq -r .url "$c")" "$cache/etopo.tif" "$(jq -r .sha256 "$c")" ;;
                    *) regions+=("$arg") ;;
                esac
            done
            if [[ ${#regions[@]} == 0 ]]; then mapfile -t regions < <(jq -r '.regions|keys[]' "$config/europe.json"); fi
            for region in "${regions[@]}"; do freeze "$cache" "$out" "$region" "$refresh"; done ;;
        *) echo 'Expected freeze, surface, extract, grid, depth or restore' >&2; exit 1 ;;
    esac
fi
