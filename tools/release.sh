#!/usr/bin/env bash
# Single trusted writer. Only the two catalog pointers are mutable.
set -euo pipefail
repo=bareboat-necessities/osm-chart-tiles
tag=tiles-europe-v1
exe=${OSEA_TRANSLATE:-./osea-translate}
source tools/sources.sh
api() { gh api "repos/$repo/$1" "${@:2}"; }
retry() {
    local pause
    for pause in 2 6 12 0; do
        if "$@" > "$state/retry.tmp"; then cat "$state/retry.tmp"; return 0; fi
        sleep "$pause"
    done
    return 1
}
inventory() {
    retry api "releases/$release_id/assets?per_page=100" --paginate --slurp > "$state/pages"
    jq 'add | map({key:.name,value:{id,size,digest,state}})|from_entries' "$state/pages" > "$state/assets.tmp"
    mv "$state/assets.tmp" "$state/assets"
}
matches() {
    jq -e --arg name "$1" --arg sha "$2" '.[$name]|.state=="uploaded" and .digest==("sha256:"+$sha)' "$state/assets" >/dev/null
}
download_asset() {
    local id
    id=$(jq -er --arg n "$1" '.[$n].id' "$state/assets") || return 1
    api "releases/assets/$id" -H 'Accept: application/octet-stream' > "$2.part" || return 1
    matches "$1" "$(hash_file "$2.part")" || return 1
    mv "$2.part" "$2"
}
available() {
    jq -e --slurpfile remote "$state/assets" '
        .assets|to_entries|all(.[]; . as $item|$remote[0][.key]|
        .state=="uploaded" and .digest==("sha256:"+$item.value.sha256) and .size==$item.value.bytes)' "$1" >/dev/null
}
load_pointer() {
    local entry=$1 path=$state/$1
    jq -e --arg name "$entry" '.[$name].size>0 and .[$name].size<=33554432' "$state/assets" >/dev/null || return 1
    retry download_asset "$entry" "$path" || return 1
    "$exe" validate "$path" || return 1
    local sha
    sha=$(hash_file "$path")
    matches "$sha.catalog.json" "$sha" && available "$path"
}
baseline() {
    local name report pack
    mkdir -p "$state/prior"
    release_id=$(retry api "releases/tags/$tag" --jq .id)
    inventory
    for name in catalog.json previous.json; do
        if load_pointer "$name"; then
            report=$(jq -er '[.assets|keys[]|select(endswith(".preservation.json"))]|select(length==1)|.[0]' "$state/$name")
            retry download_asset "$report" "$state/prior/$report"
            # The first window catalog predates stored seam attestations.
            while read -r pack; do
                retry download_asset "$pack" "$state/prior/$pack"
            done < <(jq -r '[.tiles[]|select(.seams==null)|.pack]|unique[]' "$state/$name")
            cp "$state/$name" "$state/prior/catalog.json"
            if [[ $name == previous.json ]]; then
                write_asset "$state/prior/catalog.json" mutable
                cp "$state/$name" "$state/catalog.json"
            fi
            return 0
        fi
    done
    echo 'No verified generation to extend' >&2
    return 1
}
write_asset() {
    local path=$1 kind=$2 key=${1##*/} h args=() pause
    h=$(hash_file "$path")
    if [[ $kind == mutable ]]; then
        [[ $key == catalog.json || $key == previous.json ]]
        args=(--clobber)
    else
        [[ $key == "$h".* ]]
    fi
    for pause in 1 3 8 16; do
        if matches "$key" "$h"; then return 0; fi
        if [[ $kind == immutable ]] && jq -e --arg k "$key" 'has($k)' "$state/assets" >/dev/null; then
            # A failed upload may leave a zero-byte starter. Never replace a finished hash.
            local id
            id=$(jq -er --arg k "$key" '.[$k]|select(.state=="starter" and .size==0)|.id' "$state/assets")
            api "releases/assets/$id" --method DELETE
        fi
        gh release upload "$tag" "$path" --repo "$repo" "${args[@]}" || true
        sleep "$pause"
        inventory
        if matches "$key" "$h"; then return 0; fi
    done
    echo "Upload verification failed $key" >&2
    return 1
}
reserve() {
    local next=$1 immutable=$2 count name id
    count=$(jq -n --slurpfile live "$state/assets" --slurpfile c "$next" --arg immutable "$immutable" \
        '($live[0]+$c[0].assets+{($immutable):1,"catalog.json":1,"previous.json":1})|length')
    if (( count >= 850 )); then
        # Validate both retained pointers before even constructing a retirement list.
        load_pointer catalog.json
        load_pointer previous.json
        {
            for name in "$next" "$state/catalog.json" "$state/previous.json"; do
                jq -r '.assets|keys[]' "$name"
                echo "$(hash_file "$name").catalog.json"
            done
        } | jq -Rn '[inputs]|map({key:.,value:true})|from_entries' > "$state/keep"
        jq -r --slurpfile keep "$state/keep" 'to_entries[]|select(.key|test("^[a-f0-9]{64}\\.(pack|catalog.json|preservation.json|osm.pbf|preview.png|measurements.json)$"))|select($keep[0][.key]!=true)|.value.id' "$state/assets" > "$state/retire"
        while read -r id; do
            api "releases/assets/$id" --method DELETE
            count=$((count-1))
            if (( count < 750 )); then break; fi
            sleep 1
        done < "$state/retire"
        inventory
    fi
    (( count <= 1000 )) || { echo 'Release capacity exhausted' >&2; return 1; }
}
promote() {
    local dir=$1 next=$1/catalog.json h key report
    "$exe" validate "$next"
    h=$(hash_file "$next")
    report=$(jq -er '.assets|keys[]|select(endswith(".preservation.json"))' "$next")
    # Keep a local record of verified unchanged regions across batches. Do
    # not replace a stable catalog only because source acquisition dates moved.
    local unchanged
    unchanged=$("$exe" unchanged "$state/catalog.json" "$next")
    if [[ $unchanged == no ]]; then
        reserve "$next" "$h.catalog.json"
        jq -r --slurpfile live "$state/assets" '.assets|to_entries[]|select($live[0][.key].digest!=("sha256:"+.value.sha256))|.key' "$next" > "$state/missing"
        while read -r key; do
            [[ -f $dir/$key && $key == "$(hash_file "$dir/$key")".* ]]
            # Bound concurrency. Each subprocess only writes to GitHub.
            if jq -e --arg k "$key" 'has($k)' "$state/assets" >/dev/null; then write_asset "$dir/$key" immutable; continue; fi
            gh release upload "$tag" "$dir/$key" --repo "$repo" &
            if (( $(jobs -pr | wc -l) >= 3 )); then wait -n || true; fi
        done < "$state/missing"
        wait
        inventory
        while read -r key; do write_asset "$dir/$key" immutable; done < "$state/missing"
        available "$next"
        write_asset "$dir/$h.catalog.json" immutable
        cp "$state/catalog.json" "$state/previous.json"
        write_asset "$state/previous.json" mutable
        write_asset "$next" mutable
        retry download_asset catalog.json "$state/check"
        cmp "$next" "$state/check"
        cp "$next" "$state/catalog.json"
        echo "Published $h.catalog.json"
    fi
    cp "$dir/$report" "$state/prior/"
    cp "$next" "$state/prior/catalog.json"
}
install_tiles() {
    local root=$1 mode=${2:-all} url=https://github.com/$repo/releases/download/$tag entry key h
    mkdir -p "$root"
    for entry in catalog.json previous.json; do
        fetch "$url/$entry" "$root/incoming.json" "" 33554432 || continue
        "$exe" validate "$root/incoming.json" || continue
        local ok=yes
        while read -r key; do
            h=${key%%.*}
            fetch "$url/$key" "$root/$key" "$h" 134217728 || { ok=no; break; }
            [[ $(hash_file "$root/$key") == "$h" ]] || { ok=no; break; }
        done < <(jq -r --arg mode "$mode" '.assets|keys[]|select($mode=="all" or endswith(".pack"))' "$root/incoming.json")
        if [[ $ok == yes ]] && "${OSEA_INSPECT:-./osea-inspect}" "$root/incoming.json" --verify; then mv "$root/incoming.json" "$root/catalog.json"; return 0; fi
    done
    return 1
}
if [[ ${BASH_SOURCE[0]} == "$0" ]]; then
    [[ $1 == install ]]
    install_tiles "${@:2}"
fi
