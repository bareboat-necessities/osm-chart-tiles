#!/usr/bin/env bash
source tests/common.sh
charts=$5
setup '[4.01,52.01,4.49,52.24]' 3 51 4.2 53
window harbour harbour capital passage
rows 'any(.[];.type=="NavigationLine" and .attributes.scaleMinimum<29999)'
# Exercise the publication path without any network access. Supplemental
# geography may be outside the regional working inventory.
mkdir "$root/geography"
echo '{}' > "$OSEA_CONFIG/geography.json"
reference() {
    local key=$1 sha
    cat > "$root/geography/$key.geojson"
    (cd "$root/geography"; cmake -E tar cf "$key.zip" --format=zip "$key.geojson")
    sha=$(sha256sum "$root/geography/$key.zip" | cut -d' ' -f1)
    jq --arg key "$key" --arg sha "$sha" '.[$key]={url:("https://example.org/"+$key+".zip"),sha256:$sha}' \
        "$OSEA_CONFIG/geography.json" > "$root/ref.json"
    mv "$root/ref.json" "$OSEA_CONFIG/geography.json"
}
reference borders <<'JSON'
{"type":"Feature","properties":{"ne_id":20,"featurecla":"International boundary (verify)"},"geometry":{"type":"LineString","coordinates":[[-1,49],[1,49]]}}
JSON
reference peaks <<'JSON'
{"type":"Feature","properties":{"ne_id":22,"name":"Summit","elevation":4200,"scalerank":3,"featurecla":"mountain"},"geometry":{"type":"Point","coordinates":[7,46]}}
JSON
reference cities <<'JSON'
{"type":"FeatureCollection","features":[
{"type":"Feature","properties":{"ne_id":23,"name":"Inland","adm0cap":1},"geometry":{"type":"Point","coordinates":[9,49]}},
{"type":"Feature","properties":{"ne_id":25,"name":"Port City","pop_max":1100000},"geometry":{"type":"Point","coordinates":[4.21,52.12]}}
]}
JSON
reference seas <<'JSON'
{"type":"Feature","properties":{"ne_id":24,"name":"Test Sea","featurecla":"sea","scalerank":2},"geometry":{"type":"Polygon","coordinates":[[[2,50],[3,50],[3,51],[2,51],[2,50]]]}}
JSON

"$exe" pack "$out" "$root/work" test
"$exe" bands "$root/work" "$root" "$root/result"
index=$root/result/catalog.json
"$charts" "$index" --verify
for scale in 30000000 5000000 2000000 700001 700000 200001 200000 65000 15000; do
    "$charts" "$index" --features-only --scale "$scale" --dump | jq -s . > "$root/visible"
    if (( scale >= 700001 )); then
        expect 'any(.[];.source.name=="Capital") and any(.[];.source.name=="Inland") and
          any(.[];.type=="LandElevation" and .attributes.elevation==4200) and
          any(.[];.type=="SeaAreaNamedWaterArea" and .source.name=="Test Sea" and .paths[0][0]==0) and
          ([.[]|select(.type=="AdministrationArea")|.paths[]]|sort)==[[1,-10000000,490000000,0,490000000],[1,0,490000000,10000000,490000000]]' "$root/visible"
        expect 'all(.[];.source.name!="Local light" and .type!="LateralBuoy")' "$root/visible"
    fi
    if (( scale <= 5000000 && scale >= 700001 )); then
        expect '[.[]|select(.source.name=="Port City")] | length==1 and
          .[0].id=="n8105/LandRegion" and .[0].attributes.scaleMinimum==6000000' "$root/visible"
    fi
    if (( scale <= 2000000 )); then
        expect '([.[]|select(.type=="LightAllAround" and .source.name=="West Light")]|length)==1 and
          any(.[];.type=="FogSignal" and .source.name=="West Light")' "$root/visible"
    else
        expect 'all(.[];.type!="LightAllAround")' "$root/visible"
    fi
    if (( scale <= 700000 )); then
        expect 'any(.[];.type=="NavigationLine" and .id=="w8199/NavigationLine") and
          any(.[];.source.name=="Outer Bay") and
          any(.[];.type=="RecommendedRouteCentreline" and .source.name=="Inbound") and
          ([.[]|select(.type=="Fairway" and .source.name=="Marked Channel")]|length)==2 and
          ([.[]|select(.type=="Fairway" and .source.name=="Marked Channel" and .owner)]|length)==1' "$root/visible"
    fi
done
# Detail bands must use identical corrected water, land and coastline paths.
for scale in 90000 22000 5000; do
    "$charts" "$index" --scale "$scale" --dump |
        jq -s '[.[]|select(.attributes.scaleMinimum==null)|.paths]|sort' > "$root/shore-$scale"
    expect 'length>0' "$root/shore-$scale"
    cmp "$root/shore-90000" "$root/shore-$scale"
done
expect '.bands[5].grid==0.25 and .bands[4].grid==0.25 and .broadSurface.source=="OSMSHP Full"' "$index"
reject "$charts" "$root/work/catalog.json" --catalog-only
expect '.sourceCellCount==2 and (.sourceRegions|length)==2 and
  all(.sourceRegions[]; .=="test") and (.sources.test.inputs|length)>0' "$index"
expect '.format==3 and .schema==3 and all(.assets[]; .url|contains("tiles-europe-v3-")) and [.bands[].name]==["Overview","General","Coastal","Approach","Harbor","Berthing"] and
  ([.assets[].band]|unique)==[1,2,3,4,5,6] and
  .publicBounds==[-30,30,60,75] and
  ([.tiles[]|select(.id|startswith("b1_"))|.id]|sort)==
    ([range(-30;60;15) as $x|range(30;75;15) as $y|"b1_\($x*10000000)_\($y*10000000).osea"]|sort) and
  ([.tiles[]|select(.id|startswith("b2_"))]|length)==162 and
  ([.tiles[]|select(.id|startswith("b6_"))]|length)==2' "$index"
for pair in 2000001:1 2000000:2 700001:2 700000:3 200001:3 200000:4 65001:4 65000:5 15001:5 15000:6; do
    scale=${pair%:*}
    dir=$root/s$scale
    "$charts" "$index" --scale "$scale" --bounds 4.05 52.05 4.08 52.08 --extract "$dir" --dump |
        jq -se --argjson scale "$scale" 'length>0 and all(.[]; (.attributes.scaleMinimum//$scale)>=$scale)' >/dev/null
    [[ -n $(find "$dir" -name "b${pair#*:}_*.osea") && -z $(find "$dir" -name "b[!${pair#*:}]_*.osea") ]]
done
"$charts" "$index" --scale 1 --features-only --dump | jq -s 'sort_by(.id,.paths)' > "$root/actual"
jq '[.[]|select(.attributes.scaleMinimum)]|sort_by(.id,.paths)' "$root/rows" > "$root/expected"
cmp "$root/actual" "$root/expected"
for bad in '.format=2 | .schema=2' '.bands[1].above=5' '.tiles[0].id="b6_0_0.osea"' '.tiles[0].offset=1' '.assets[].url="other"'; do
    jq "$bad" "$index" > "$root/bad.json"
    reject "$charts" "$root/bad.json" --catalog-only
done
# Check the first publication with a frozen coverage baseline. Stop after
# staging the packs, restart, then repeat with no changes or uploads.
source tools/release.sh
source tests/mock-releases.sh
chart_product
mkdir "$remote/tiles-europe-catalog-v2"
jq '.format=2 | .schema=2 | del(.publicBounds,.frontagePolicy) |
    .tiles += [{id:"b1_-450000000_300000000.osea"},{id:"b2_0_250000000.osea"},
               {id:"b3_600000000_450000000.osea"},{id:"b6_0_750000000.osea"}]' "$index" > "$remote/tiles-europe-catalog-v2/catalog.json"
open_release "$catalog_tag" create
publication_baseline "$root/work/catalog.json"
check_bands "$state/active.json" "$index"
jq 'del(.tiles[0])' "$index" > "$root/missing.json"
reject check_bands "$state/active.json" "$root/missing.json"
jq '.sourceCatalogSHA256="new" | del(.tiles[-1])' "$index" > "$root/lost-detail.json"
reject check_bands "$state/active.json" "$root/lost-detail.json"
jq '.sourceCatalogSHA256="new" | .tiles += [{id:"b4_600000000_300000000.osea"}]' "$index" > "$root/outside.json"
reject check_bands "$state/active.json" "$root/outside.json"
jq '.tiles[0].features+=1' "$index" > "$root/different.json"
reject check_bands "$state/active.json" "$root/different.json"
jq 'del(.tiles[0])' "$root/work/catalog.json" > "$root/lost-source.json"
reject check_coverage "$state/active.json" "$root/lost-source.json"
(
    # Stop before the mutable pointer. All immutable assets remain available.
    write_asset() { [[ $2 != "$index" ]] || exit 76; }
    publish_snapshot "$root/result"
) && exit 1 || [[ $? == 76 ]]
[[ ! -f $remote/$catalog_tag/catalog.json && -s $root/uploads ]]
state=$root/restart
open_release "$catalog_tag" create
publication_baseline "$root/work/catalog.json"
publish_snapshot "$root/result"
[[ $(tail -1 "$root/uploads") == "$catalog_tag/catalog.json" ]]
[[ $(grep -c '\.pack$' "$root/uploads") == $(jq '.assets|length' "$index") ]]
cmp "$index" "$remote/$catalog_tag/catalog.json"
rm "$root/uploads"
publication_baseline "$root/work/catalog.json"
publish_snapshot "$root/result"
[[ ! -e $root/uploads ]]

# Three rows of 16 small houses face the straight bank at 4.2 E. The rear
# rows near The Hague are screened, except for a boathouse. A sparse pair
# survives in town. Beyond the city radius, 27 houses stay while 42 qualify.
mkdir "$root/urban"
fixture=$root/urban
awk '
function house(id,x,y,type,    j) {
    for(j=0;j<4;j++)
        printf "<node id=\"%d\" version=\"1\" lon=\"%.7f\" lat=\"%.7f\"/>\n",
            id*10+j,x-(j>=2)*.00016,y+(j==1 || j==2)*.000043
    printf "<way id=\"%d\" version=\"1\"><tag k=\"building\" v=\"%s\"/>",id,type
    for(j=0;j<=4;j++) printf "<nd ref=\"%d\"/>",id*10+(j%4)
    print "</way>"
}
BEGIN {
    print "<osm version=\"0.6\">"
    for(r=0;r<3;r++)
        for(i=0;i<16;i++)
            house(9000+r*100+i,4.19990-r*.00021,52.17+i*.000075,
                  r==2 && i==8 ? "boathouse" : "yes")
    house(9300,4.19990,52.06,"yes")
    house(9301,4.19955,52.06,"yes")
    for(r=0;r<3;r++) {
        for(i=0;i<9;i++)
            house(9400+r*10+i,4.19990-r*.00021,52.205+i*.000075,"yes")
        for(i=0;i<14;i++)
            house(9500+r*20+i,4.19990-r*.00021,52.22+i*.000048,"yes")
    }
    print "</osm>"
}' > "$fixture/blocks.osm"
window urban-test blocks
rows '[.[]|select(.type=="Building")]|length==119'
"$exe" pack "$out" "$root/urban-work" test
"$exe" bands "$root/urban-work" "$root" "$root/urban-bands"
next=$root/urban-bands/catalog.json
"$charts" "$next" --verify
for scale in 16000 5000; do
    "$charts" "$next" --features-only --scale "$scale" --dump |
      jq -se '([.[]|select(.type=="Building")|.id]|sort) ==
        (([range(9000;9016)|"w\(.)/Building"] +
          ["w9208/Building","w9300/Building","w9301/Building"] +
          [range(0;3) as $r|range(0;9)|"w\(9400+10*$r+.)/Building"] +
          [range(9500;9514)|"w\(.)/Building"])|sort)' >/dev/null
done
expect '.frontagePolicy==1 and ([.tiles[].omittedBuildings|numbers]==[59,59])' "$next"
jq 'del(.frontagePolicy) | .tiles[] |=
    (.features += (.omittedBuildings//0) | del(.omittedBuildings))' "$next" > "$root/old-policy.json"
check_bands "$root/old-policy.json" "$next"
check_bands "$next" "$next"
jq '(.tiles[]|select(.omittedBuildings)) |= (.features-=1 | .omittedBuildings+=1)' "$next" > "$root/drift.json"
reject check_bands "$next" "$root/drift.json"

# Exercise both sides of the western cutoff with real generated source
# cells. The working pack still contains both slices and remains verified.
fixture=tests/fixtures
setup '[-30.10,52.01,-29.90,52.20]' -31 51 -29.95 53
window edge harbour
"$exe" pack "$out" "$root/edge-work" test
expect '(.tiles|length)==2' "$root/edge-work/catalog.json"
"$exe" bands "$root/edge-work" "$root" "$root/edge-bands"
expect '.sourceCellCount==1 and (.sourceRegions|keys)==["-300000000_520000000.osea"] and
    [.tiles[]|select(.id|test("^b[3-6]_"))|.id] ==
    ["b3_-300000000_512500000.osea","b4_-300000000_520000000.osea",
     "b5_-300000000_520000000.osea","b6_-300000000_520000000.osea"]' "$root/edge-bands/catalog.json"
