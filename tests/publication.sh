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
"jobs":{"west":{"inputs":["a"],"cells":[[[0,0],["a"]]]},"east":{"inputs":["a"],"cells":[[[1,0],["a"]]]},"north":{"inputs":["a"],"cells":[[[0,1],["a"]],[[-1,0],["a"]]]}}}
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
    echo unrelated > a.9.9.route.zst
    zip -q -j a.zip a.9.9.route.zst "$root/a.json" "$root/a.versions" "$root/"*.route.zst
    for k in b c; do
        echo '{}' > "$k.json"
        touch "$k.versions"
        zip -q "$k.zip" "$k.json" "$k.versions"
    done
    jq '{jobs:{west:{inputs:["a","b"],cells:(.jobs.west.cells+.jobs.north.cells)},
               east:{inputs:["a","b","c"],cells:.jobs.east.cells}}}' "$plan" > regions.json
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
    export MEMBERS='["west","east"]' ROUTED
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
    state=$PWD
    artifacts 42 > producer
    jq -n --arg h "$(hash_file c.zip)" '{"pbf-c":{id:19,digest:("sha256:"+$h)}}' > retries
    available_inputs retries producer > available
    echo '{"done":{},"gaps":{}}' > work
    ROUTED=$("$exe" ready regions.json available work 1 | jq -ce '.[0].artifacts')
    rm pages  # workers must never list the producer again
    bash tools/actions.sh inputs
    for file in "$root/a.json" "$root/a.versions" "$root/"*.route.zst b.json b.versions c.json c.versions; do
        cmp "$file" "routed/${file##*/}"
    done
    [[ ! -e routed/a.9.9.route.zst ]]
    mv routed good
    printf x >> b.zip
    reject bash tools/actions.sh inputs
    mv routed damaged
    ROUTED=$(jq -c 'del(.b)' <<< "$ROUTED")
    reject bash tools/actions.sh inputs
    [[ ! -e routed ]]
)
"$exe" batch "$plan" "$root/out" "$root/first" - west east north
"$exe" audit "$root/first"
# The build can start with a partial set, but it cannot remove a published
# chart even if it recovers more cells elsewhere.
jq '{sourceCellCount:(.tiles|length),sourceRegions:(.tiles|map({key:.id,value:.region})|from_entries)}' \
    "$root/subset/catalog.json" > "$root/public"
check_coverage "$root/public" "$root/first/catalog.json"
check_coverage "$root/public" "$root/subset/catalog.json"
jq 'del(.tiles[0])' "$root/subset/catalog.json" > "$root/no-cells"
reject check_coverage "$root/public" "$root/no-cells"
jq --slurpfile a "$root/subset/catalog.json" '.tiles |= map(select(.id!=$a[0].tiles[0].id))' \
    "$root/first/catalog.json" > "$root/other"
reject check_coverage "$root/public" "$root/other"
jq '.sourceCellCount+=1' "$root/public" > "$root/bad-public"
reject check_coverage "$root/bad-public" "$root/first/catalog.json"
"$exe" remaining "$plan" "$root/first/catalog.json" > "$root/work"
expect '.missingTiles==0 and .inputs==[] and (.done|length)==3' "$root/work"
"$exe" batch "$plan" "$root/out" "$root/subset" - west
"$exe" remaining "$plan" "$root/subset/catalog.json" > "$root/work"
expect '.missingTiles==3 and .gaps=={east:1,north:2} and .done=={west:true} and .inputs==["a"]' "$root/work"
# A new source day refreshes covered regions too. Missing areas come first.
jq '.jobs.north.inputs=["z"] | .jobs.east.inputs=["z"] | .sources.z="new"' "$plan" > "$root/new-plan"
"$exe" remaining "$root/new-plan" "$root/subset/catalog.json" > "$root/work"
expect '.done=={} and .missingTiles==3 and .priorityInputs==1 and .inputs==["z","a"]' "$root/work"
"$exe" remaining "$root/new-plan" "$root/first/catalog.json" > "$root/work"
expect '.done=={} and .missingTiles==0 and .inputs==["a","z"]' "$root/work"
"$exe" batch "$plan" "$root/out" "$root/same" "$root/first" west > "$root/delta"
expect '.reusedTiles==4 and .changedTiles==0' "$root/delta"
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
expect '.reusedTiles==3 and .changedTiles==1' "$root/delta"
expect 'any(.assets[];has("unused")) and (.sources["coast-west"].revisions.a.url=="test")' "$root/next/catalog.json"
# Use the real publisher with tag-scoped paginated API responses.
state=$root/state
remote=$root/remote
mkdir -p "$state/prior" "$remote"
export GITHUB_SHA=fixture
sleep() { :; }
gh() {
    local tag key name value id path
    if [[ $1 == release && $2 == upload ]]; then
        tag=$3
        key=${4##*/}
        if [[ -e $remote/$tag/$key ]]; then
            [[ ${7:-} == --clobber && $tag == "$catalog_tag" && $key == catalog.json ]] || return 1
        fi
        cp "$4" "$remote/$tag/" || return 1
        echo "$tag/$key" >> "$root/uploads"
        return
    fi
    [[ $1 == api ]] || return 1
    path=${2#repos/"$repo"/}
    case $path in
        releases/tags/*)
            tag=${path##*/}
            [[ -e $remote/$tag ]] || return 1
            stat -c%i "$remote/$tag" ;;
        releases)
            for value in "$@"; do
                if [[ $value == tag_name=* ]]; then tag=${value#tag_name=}; fi
            done
            mkdir "$remote/$tag" && stat -c%i "$remote/$tag" ;;
        releases/assets/*)
            id=${path##*/}
            name=$(find "$remote" -type f -inum "$id")
            if [[ $3 == --method && $4 == DELETE ]]; then rm "$name"; else cat "$name"; fi ;;
        releases/*/assets?per_page=100)
            [[ $3 == --paginate && $4 == --slurp ]] || return 1
            id=${path#releases/}
            tag=$(find "$remote" -type d -inum "${id%%/*}")
            for name in "$tag"/*; do
                [[ -f $name ]] || continue
                echo "${name##*/} $(hash_file "$name") $(stat -c'%s %i' "$name")"
            done | jq -Rn '[inputs|split(" ")|{name:.[0],state:"uploaded",digest:("sha256:"+.[1]),
                size:(.[2]|tonumber),id:(.[3]|tonumber)}] | [ .[:1], .[1:] ]' ;;
        *) return 1 ;;
    esac
}
[[ $catalog_tag == tiles-europe-build-v2 ]]
expect 'all(.assets|to_entries[]|select(.key|endswith(".preservation.json"));
    .value.url|contains("/tiles-europe-build-v2/"))' "$root/first/catalog.json"
expect '([.tiles[].url|split("/")[-2]]|unique)==["tiles-europe-build-v2-e0","tiles-europe-build-v2-w15"]' "$root/first/catalog.json"
"$exe" repack "$root/first" "$root/regrouped"
"$exe" audit "$root/regrouped"
[[ $("$exe" unchanged "$root/first/catalog.json" "$root/regrouped/catalog.json") == yes ]]
publish_snapshot "$root/regrouped"
[[ $(find "$remote/$catalog_tag" -name '*catalog.json' | wc -l) == 2 ]]
[[ $(find "$remote/$build_tag" -name '*.preservation.json' | wc -l) == 1 ]]
[[ $(find "$remote" -name '*.pack' | wc -l) == 2 ]]
cmp "$remote/$catalog_tag/catalog.json" "$root/first/catalog.json"
state=$root/restart
baseline
rm "$root/uploads"
promote "$root/same"
[[ ! -e $root/uploads ]]
promote "$root/next"
[[ $(grep -c '\.pack$' "$root/uploads") == 1 ]]
[[ $(tail -1 "$root/uploads") == "$catalog_tag/catalog.json" ]]
cmp "$remote/$catalog_tag/catalog.json" "$root/next/catalog.json"
fetch() {
    local path=${1#https://github.com/"$repo"/releases/download/}
    echo "$path" >> "$remote/fetches"
    cp "$remote/$path" "$2"
}
install_tiles "$root/cache"
"$exe" audit "$root/cache"
install_tiles "$root/packs" packs
[[ -z $(find "$root/packs" -name '*.preservation.json') ]]
echo 'broken' > "$(find "$remote/tiles-europe-build-v2-w15" -name '*.pack' -print -quit)"
reject install_tiles "$root/broken"
[[ ! -e $root/broken/catalog.json ]]
printf '{' > "$remote/$catalog_tag/catalog.json"
rm "$remote/fetches"
reject install_tiles "$root/cache"
[[ $(cat "$remote/fetches") == "$catalog_tag/catalog.json" ]]
cmp "$root/cache/catalog.json" "$root/next/catalog.json"

# A thousand unrelated assets in one area block that area alone.
cp "$state/live" "$state/next"
east=tiles-europe-build-v2-e0
west=tiles-europe-build-v2-w15
jq -n 'reduce range(1000) as $n ({}; .["custom-"+($n|tostring)]={id:$n})' > "$state/assets/$east"
[[ $(projected_count "$east") -gt 1000 && $(projected_count "$west") == 1 ]]
# Model an inventory that remains full after a refresh.
( inventory() { :; }; reject reserve "$east"; reserve "$west" )

# A valid generation digest cannot authorize an obsolete policy or missing evidence.
mkdir "$root/invalid"
cp "$root/first/"*.{pack,preservation.json} "$root/invalid/"
for change in '.mapping=3' '.scamin=5' '.bindingIndex="stale"' 'del(.sourceOrder)' \
              '(.assets[].url,.tiles[].url) |= sub("tiles-europe-build-v2-e0"; "tiles-europe-v1-n0-e0")' \
              '(.assets[].url,.tiles[].url) |= sub("tiles-europe-build-v2-e0"; "tiles-europe-v2-n0-e0")' \
              '(.assets[].url) |= sub("tiles-europe-build-v2/"; "tiles-europe-evidence-v1/")' \
              '.tiles[0].url="https://example.org"' 'del(.sourceInventory)' 'del(.tiles[0].seams)'; do
    jq -cS "del(.generation) | $change" "$root/first/catalog.json" > "$root/body"
    jq -cS --arg h "$(hash_file "$root/body")" '.generation=$h' "$root/body" > "$root/invalid/catalog.json"
    reject "$exe" validate "$root/invalid/catalog.json"
    reject "$exe" batch "$plan" "$root/out" "$root/bad" "$root/invalid" east
done
jq 'del(.translationSha256)' "$plan" > "$root/stale"
reject "$exe" batch "$root/stale" "$root/out" "$root/bad" - east
