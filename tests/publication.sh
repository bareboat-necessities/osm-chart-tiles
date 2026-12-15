#!/usr/bin/env bash
source tests/common.sh
source tools/release.sh
setup '[0,0,0.5,0.25]' -1 -1 1 0.125
plan=$root/plan
cat > "$plan" <<'EOF'
{"policy":{"contextDegrees":0.06},"sources":{"a":"test"},"indexSha256":"fixture","pilot":null,
"jobs":{"west":{"inputs":["a"],"cells":[[[0,0],["a"]]]},"east":{"inputs":["a"],"cells":[[[1,0],["a"]]]},"north":{"inputs":["a"],"cells":[[[0,1],["a"]]]}}}
EOF
build() {
    pbf "$1" a
    "$exe" route "$plan" a "$root/a.osm.pbf" "$root"
    "$exe" group "$plan" "$root" "$root" "$root/out" west east north
}
build original
# A regional worker can recover an extract without a coordinator workspace.
(
    mkdir "$root/recover"
    ln -s "$PWD/tools" "$root/recover/"
    cd "$root/recover"
    zip -q -j routed.zip "$root/a.json" "$root/a.versions" "$root/"*.route.zst
    gh() {
        [[ $1 == api && $2 == repos/*/actions/artifacts/17/zip ]] || return 1
        cat routed.zip
    }
    export -f gh
    unset state
    RECOVERED=$(jq -cn --arg h "$(hash_file routed.zip)" '[{id:17,digest:("sha256:"+$h)}]') \
        bash tools/actions.sh recover
    for file in "$root/a.json" "$root/a.versions" "$root/"*.route.zst; do
        cmp "$file" "routed/${file##*/}"
    done
)
"$exe" batch "$plan" "$root/out" "$root/first" - west east north
"$exe" audit "$root/first"
"$exe" batch "$plan" "$root/out" "$root/same" "$root/first" west > "$root/delta"
expect '.reusedTiles==3 and .changedTiles==0' "$root/delta"
[[ $("$exe" unchanged "$root/first/catalog.json" "$root/same/catalog.json") == yes ]]
[[ -z $(find "$root/same" -name '*.pack') ]]
cp "$root/out/worker-west.json" "$root/good"
jq '.edges[5][3]=("f"*64)' "$root/good" > "$root/out/worker-west.json"
reject "$exe" batch "$plan" "$root/out" "$root/bad" "$root/first" west
jq '.tiles=[]' "$root/good" > "$root/out/worker-west.json"
reject "$exe" batch "$plan" "$root/out" "$root/bad" "$root/first" west
cp "$root/good" "$root/out/worker-west.json"
printf x >> "$root/out/0_0.osea"
reject "$exe" batch "$plan" "$root/out" "$root/bad" - west
# Same dated URL with changed source bytes must fail, even on a single region.
build rename
reject "$exe" batch "$plan" "$root/out" "$root/bad" "$root/first" west
sed -i 's/"a":"test"/"a":"next"/' "$plan"
build rename
"$exe" batch "$plan" "$root/out" "$root/next" "$root/first" east > "$root/delta"
expect '.reusedTiles==2 and .changedTiles==1' "$root/delta"
expect 'any(.assets[];has("unused")) and (.sources["coast-west"].revisions.a.url=="test")' "$root/next/catalog.json"
# Exercise real release ordering against a local inventory with server digests.
state=$root/state
remote=$root/remote
mkdir -p "$state/prior" "$remote"
cp "$root/first"/* "$remote/"
cp "$root/first/catalog.json" "$state/"
inventory() {
    (cd "$remote"; sha256sum * | while read -r h name; do echo "$name $h $(stat -c%s "$name")"; done) |
        jq -Rn '[inputs|split(" ")|{key:.[0],value:{state:"uploaded",digest:("sha256:"+.[1]),size:(.[2]|tonumber)}}]|from_entries' > "$state/assets"
}
gh() {
    [[ $1 == release && $2 == upload && $3 == "$tag" ]]
    local file=$4 key=${4##*/}
    if [[ -e $remote/$key ]]; then [[ ${7:-} == --clobber && $key =~ ^(catalog|previous).json$ ]]; fi
    cp "$file" "$remote/"
    echo "$key" >> "$root/uploads"
}
download_asset() { cp "$remote/$1" "$2"; }
sleep() { :; }
inventory
promote "$root/same"
[[ ! -e $root/uploads ]]
promote "$root/next"
[[ $(grep -c '\.pack$' "$root/uploads") == 1 ]]
[[ $(tail -2 "$root/uploads") == $'previous.json\ncatalog.json' ]]
cmp "$remote/previous.json" "$root/first/catalog.json"
cmp "$remote/catalog.json" "$root/next/catalog.json"
"$exe" audit "$remote"
# Interrupted pointer replacement must fall back without exposing damaged data.
printf '{' > "$remote/catalog.json"
fetch() { cp "$remote/${1##*/}" "$2"; }
install_tiles "$root/cache"
cmp "$root/cache/catalog.json" "$remote/previous.json"
"$reader" "$root/cache/catalog.json" --verify
echo 'broken' > "$(echo "$root/first"/*.pack | sed 's@/first/@/remote/@')"
reject install_tiles "$root/broken"
[[ ! -e $root/broken/catalog.json ]]

# Window-only releases did not have a source order, progress or stored
# seam signatures. Recompute the evidence from the retained, verified slice.
legacy=$root/window
mkdir "$legacy"
cp "$root/first/"*.{pack,preservation.json} "$legacy/"
jq -cS 'del(.generation,.progress,.sourceOrder,.sourceInventory,.tiles[].seams,
    .sources[].inputKeys,.sources[].planSha256,.tiles[].inputs) | .mapping=2' \
    "$root/first/catalog.json" > "$root/body"
jq -cS --arg h "$(hash_file "$root/body")" '.generation=$h' "$root/body" > "$legacy/catalog.json"
"$exe" batch "$plan" "$root/out" "$root/extended" "$legacy" east
expect '(.tiles|length)==3 and all(.tiles[];(.seams|length)==4) and
    .sources["coast-west"].mapping==2 and .sourceOrder==["a"]' "$root/extended/catalog.json"
[[ $("$exe" unchanged "$legacy/catalog.json" "$root/extended/catalog.json") == no ]]
truncate -s 2 "$legacy/"*.pack
reject "$exe" batch "$plan" "$root/out" "$root/bad" "$legacy" east
