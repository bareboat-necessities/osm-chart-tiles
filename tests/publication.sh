#!/usr/bin/env bash
source tests/common.sh
source tools/release.sh
setup '[0,0,0.5,0.25]' -1 -1 1 0.125
plan=$root/plan
jq -c --arg translation "$(hash_file "$OSEA_CONFIG/translation.json")" \
    --arg binding "$(hash_file "$OSEA_CONFIG/bindings.json")" '
    . + {translationSha256:$translation,bindingIndex:$binding,shoreMetres:50,roadMetres:200,
         sourceOrder:["a"],inlandPolicySha256:"fixture",inlandIndexSha256:"fixture"}
' > "$plan" <<'EOF'
{"policy":{"contextDegrees":0.06},"sources":{"a":"test"},"indexSha256":"fixture","pilot":null,
"jobs":{"west":{"inputs":["a"],"cells":[[[0,0],["a"]]]},"east":{"inputs":["a"],"cells":[[[1,0],["a"]]]},"north":{"inputs":["a"],"cells":[[[0,1],["a"]]]}}}
EOF
build() {
    pbf "$1" a
    "$exe" route "$plan" a "$root/a.osm.pbf" "$root"
    "$exe" group "$plan" "$root" "$root" "$root/out" west east north
}
build original
# Verify a grouped dispatch spanning two producer pages and a retry run.
(
    mkdir "$root/worker"
    ln -s "$PWD/tools" "$root/worker/"
    cd "$root/worker"
    zip -q -j a.zip "$root/a.json" "$root/a.versions" "$root/"*.route.zst
    for k in b c; do
        echo '{}' > "$k.json"
        touch "$k.versions"
        zip -q "$k.zip" "$k.json" "$k.versions"
    done
    echo '{"jobs":{"west":{"inputs":["a","b"]},"east":{"inputs":["b","c"]}}}' > regions.json
    jq -cn --arg a "$(hash_file a.zip)" --arg b "$(hash_file b.zip)" '
        [{artifacts:[{id:17,name:"pbf-a",expired:false,digest:("sha256:"+$a)}]},
         {artifacts:[{id:18,name:"pbf-b",expired:false,digest:("sha256:"+$b)}]}]' > pages
    gh() {
        [[ $1 == api ]] || return 1
        case "$2" in
            repos/*/actions/runs/42/artifacts?per_page=100)
                [[ $3 == --paginate && $4 == --slurp ]] || return 1
                cat pages ;;
            repos/*/actions/artifacts/17/zip) cat a.zip ;;
            repos/*/actions/artifacts/18/zip) cat b.zip ;;
            repos/*/actions/artifacts/19/zip) cat c.zip ;;
            *) return 1 ;;
        esac
    }
    export -f gh
    unset state
    export SOURCE=42 MEMBERS='["west","east"]' RECOVERED
    RECOVERED=$(jq -cn --arg h "$(hash_file c.zip)" '[{id:19,digest:("sha256:"+$h)}]')
    # Retry only failed downloads in this batch, even if outputs from
    # earlier attempts or unrelated sources are present on other pages.
    export GITHUB_RUN_ID=42 ATTEMPT=3 SOURCES='["slovenia","south-fed-district","a","b"]'
    cp pages originals
    jq '.[0].artifacts += (["retry-3-a","retry-2-b","retry-3-unrelated","retry-3-slovenia"] |
            map({name:.,expired:false})) |
        .[1].artifacts += [{name:"retry-3-south-fed-district",expired:false},
                           {name:"pbf-slovenia",expired:true}]' originals > pages
    [[ $(bash tools/actions.sh retry-list) == '["slovenia","south-fed-district"]' ]]
    jq '.[1].artifacts += [{name:"pbf-slovenia",expired:false}]' pages > next
    mv next pages
    ATTEMPT=4
    jq '.[1].artifacts += [{name:"retry-4-south-fed-district",expired:false}]' pages > next
    mv next pages
    [[ $(bash tools/actions.sh retry-list) == '["south-fed-district"]' ]]
    SOURCES='["slovenia","a","b"]'
    [[ $(bash tools/actions.sh retry-list) == '[]' ]]
    sleep() { :; }
    export -f sleep
    SOURCES='["unknown"]'
    reject bash tools/actions.sh retry-list
    source tools/actions.sh
    echo '{}' > absent
    [[ $(missing_inputs "$plan" absent) == *'for a (3 dependent regions)' ]]
    # A final poll may find a producer upload or a recovered extract
    # after the last round of scheduling.
    echo '{"pbf-a":{"id":17}}' > present
    available_inputs absent present > available
    [[ -z $(missing_inputs "$plan" available) ]]
    available_inputs present absent > available
    [[ -z $(missing_inputs "$plan" available) ]]
    mv originals pages
    bash tools/actions.sh inputs
    for file in "$root/a.json" "$root/a.versions" "$root/"*.route.zst b.json b.versions c.json c.versions; do
        cmp "$file" "routed/${file##*/}"
    done
    mv routed good
    printf x >> b.zip
    reject bash tools/actions.sh inputs
    mv routed damaged
    echo '[]' > pages
    reject bash tools/actions.sh inputs
)
"$exe" batch "$plan" "$root/out" "$root/first" - west east north
"$exe" audit "$root/first"
"$exe" batch "$plan" "$root/out" "$root/same" "$root/first" west > "$root/delta"
expect '.reusedTiles==3 and .changedTiles==0' "$root/delta"
[[ $("$exe" unchanged "$root/first/catalog.json" "$root/same/catalog.json") == yes ]]
[[ -z $(find "$root/same" -name '*.pack') ]]
cp "$root/out/worker-west.json" "$root/good"
jq 'del(.report.mappedSource)' "$root/good" > "$root/out/worker-west.json"
reject "$exe" batch "$plan" "$root/out" "$root/bad" "$root/first" west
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

# A valid generation digest cannot authorize an obsolete policy or missing evidence.
mkdir "$root/invalid"
cp "$root/first/"*.{pack,preservation.json} "$root/invalid/"
for change in '.mapping=3' '.scamin=5' '.bindingIndex="stale"' 'del(.sourceOrder)' \
              'del(.sourceInventory)' 'del(.tiles[0].seams)'; do
    jq -cS "del(.generation) | $change" "$root/first/catalog.json" > "$root/body"
    jq -cS --arg h "$(hash_file "$root/body")" '.generation=$h' "$root/body" > "$root/invalid/catalog.json"
    reject "$exe" validate "$root/invalid/catalog.json"
    reject "$exe" batch "$plan" "$root/out" "$root/bad" "$root/invalid" east
done
jq 'del(.translationSha256)' "$plan" > "$root/stale"
reject "$exe" batch "$root/stale" "$root/out" "$root/bad" - east
