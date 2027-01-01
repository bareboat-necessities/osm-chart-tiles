#!/usr/bin/env bash
# Copyright (c) 2026 Mikhail Grushinskiy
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
# Distinct synthetic coasts ensure the encoder uses the advertised
# level for each band. A metadata-only change must fail this test.
(
    cp -r "$OSEA_CONFIG" "$root/levels"
    export OSEA_CONFIG=$root/levels
    for spec in low:4.21 medium:4.22 high:4.23; do
        name=${spec%:*}
        "$surface" "$root/shp/$name.shp" 3 51 "${spec#*:}" 53
        sums=$(cd "$root/shp"; sha256sum "$name".* |
            jq -Rn '[inputs|split("  ")|{key:.[1],value:.[0]}]|from_entries')
        jq --arg name "$name" --argjson sums "$sums" '.levels[$name].components=$sums' \
            "$OSEA_CONFIG/basemap.json" > "$root/level.json"
        mv "$root/level.json" "$OSEA_CONFIG/basemap.json"
    done
    # Check broad-only acquisition against the same verified files. A
    # request outside the three broad levels would require an unexpected download.
    (
        source tools/sources.sh
        jq '.levels |= with_entries(.value.url=("fixture/"+.key)) |
            .url="fixture/catalog"' "$OSEA_CONFIG/basemap.json" > "$root/levels.json"
        mv "$root/levels.json" "$OSEA_CONFIG/basemap.json"
        fetch() {
            [[ $1 == fixture/catalog ]] || exit 1
            printf 'fixture/%s\n' low medium high > "$2"
        }
        surface "$root" broad
        mv "$root/shp/high.shp" "$root/held.shp"
        if (surface "$root" broad); then echo "Missing High sheet went unnoticed" >&2; exit 1; fi
        mv "$root/held.shp" "$root/shp/high.shp"
    )
    # Freeze the test inventory with the same verified sheet digests.
    "$exe" pack "$out" "$root/levels-work" test
    "$exe" bands "$root/levels-work" "$root" "$root/levels-result"
    for spec in 5000000:42100000 1000000:42200000 350000:42300000; do
        "$charts" "$root/levels-result/catalog.json" --scale "${spec%:*}" --surfaces-only --dump \
            --bounds 4.20 52.20 4.24 52.22 |
            jq -se --argjson x "${spec#*:}" 'any(.[] | select(.type=="LandArea") | .edges[]?;
              . as $p | any(range(1;length;2);$p[.]==$x))' >/dev/null
    done
)
# Neither the number of workers nor the 15-degree area partition can
# alter pack order, catalog metadata, or relative byte offsets.
"$exe" bands "$root/work" "$root" "$root/serial" 1
diff -qr "$root/result" "$root/serial"
reject "$exe" bands "$root/work" "$root" "$root/bad" 0
reject "$exe" bands "$root/work" "$root" "$root/bad" 9
reject "$exe" band-inputs "$root/work/catalog.json" 4 4
for part in 0 1 2 3; do
    "$exe" band-inputs "$root/work/catalog.json" "$part" 4 > "$root/downloads-$part"
    "$exe" bands "$root/work" "$root" "$root/part-$part" 2 "$part" 4
    for file in "$root/part-$part/"*.pack; do cmp "$file" "$root/result/${file##*/}"; done
done
cmp <(cat "$root"/downloads-* | cut -f2 | sort -u) \
    <(jq -r '.assets | keys[] | select(endswith(".pack"))' "$root/work/catalog.json")
"$exe" join-bands "$root/work/catalog.json" "$root/merged" "$root"/part-*/catalog.json
cmp "$index" "$root/merged/catalog.json"
reject "$exe" join-bands "$root/work/catalog.json" "$root/bad" "$root"/part-{0,1,2,2}/catalog.json
jq '.tiles[0].features[0]+=1' "$root/part-0/catalog.json" > "$root/altered.json"
reject "$exe" join-bands "$root/work/catalog.json" "$root/bad" "$root/altered.json" "$root"/part-{1,2,3}/catalog.json
"$charts" "$index" --verify
for scale in 30000000 10000001 10000000 5000001 5000000 2000001 2000000 700001 700000 200001 200000 65000 15000; do
    "$charts" "$index" --features-only --scale "$scale" --dump | jq -s . > "$root/visible"
    jq -e --argjson scale "$scale" '
      ([.[]|select(.type=="River" and (.source.name//""|startswith("Width ")))|.source.width|tonumber]|unique) ==
      ([ [500,5000000],[150,2000000],[50,700000],[25,200000],[15,65000],[10,15000] ] |
       map(select(.[1]>=$scale)|.[0])|sort)' "$root/visible" >/dev/null
    if (( scale >= 700001 )); then
        expect 'any(.[];.source.name=="Capital") and any(.[];.source.name=="Inland") and
          any(.[];.type=="LandElevation" and .attributes.elevation==4200) and
          any(.[];.type=="SeaAreaNamedWaterArea" and .source.name=="Test Sea" and .paths[0][0]==0) and
          ([.[]|select(.type=="AdministrationArea")|.paths[]]|sort)==[[1,-10000000,490000000,0,490000000],[1,0,490000000,10000000,490000000]]' "$root/visible"
        expect 'all(.[];.source.name!="Local light" and .source.name!="Short Light" and
          .source.name!="Small Stream" and .type!="LateralBuoy" and (.id|startswith("n2/")|not))' "$root/visible"
    fi
    if (( scale <= 5000000 && scale >= 700001 )); then
        expect '[.[]|select(.source.name=="Port City")] | length==1 and
          .[0].id=="n8105/LandRegion" and .[0].attributes.scaleMinimum==6000000' "$root/visible"
    fi
    if (( scale <= 10000000 )); then
        expect '([.[]|select(.type=="LightAllAround" and .source.name=="West Light")]|length)==1 and
          any(.[];.type=="FogSignal" and .source.name=="West Light") and
          any(.[];.type=="DeepWaterRouteCentreline" and .paths[0][0]==1) and
          any(.[];.type=="RecommendedRouteCentreline" and .source.name=="Inbound") and
          ([.[]|select(.type=="TrafficSeparationSchemeLanePart")] |
            length==2 and ([.[]|select(.owner)]|length)==1 and
            all(.[];.paths[0][0]==2 and .edges[0][0]==1) and
            all(.[].edges[];. as $p|any(range(1;length;2);$p[.]!=42500000)))' "$root/visible"
    else
        expect 'all(.[];.type!="LightAllAround" and .type!="RecommendedRouteCentreline")' "$root/visible"
    fi
    if (( scale <= 5000000 )); then
        expect 'any(.[];.id=="n8120/LightSectored/sectors" and
            .attributes.sectorCharacteristics[0].lightSector[0].valueOfNominalRange==10 and
            .links[0]==["StructureEquipment","n8120/Landmark"]) and
          any(.[];.id=="w8204/Canal" and .paths[0][0]==1) and
          ([.[]|select(.id=="w8201/Canal" and .paths[0][0]==1)]|length)==2 and
          ([.[]|select(.type=="Fairway" and .source.name=="Marked Channel")]|length)==2 and
          ([.[]|select(.type=="Fairway" and .source.name=="Marked Channel" and .owner)]|length)==1' "$root/visible"
    else
        expect 'all(.[];.source.name!="Sector Light" and .type!="Fairway")' "$root/visible"
    fi
    if (( scale <= 2000000 )); then
        expect 'any(.[];.id=="w8199/NavigationLine" and .paths[0][0]==1)' "$root/visible"
    else
        expect 'all(.[];.type!="NavigationLine")' "$root/visible"
    fi
    # Overview and General join the two cells of a limit into one line.
    if (( scale > 4999999 )); then
        expect 'all(.[];.type!="TerritorialSeaArea")' "$root/visible"
    elif (( scale > 700000 )); then
        expect '[.[]|select(.id=="w9301/TerritorialSeaArea")]|length==1 and .[0].owner and
            (.[0].paths|length==1 and .[0][0]==1)' "$root/visible"
    else
        expect '[.[]|select(.id=="w9301/TerritorialSeaArea")]|length==2' "$root/visible"
    fi
    if (( scale <= 700000 )); then
        expect 'any(.[];.source.name=="Outer Bay")' "$root/visible"
    fi
    # The reference sheet puts dry land here. The verified lake and the
    # separate island must survive even when both names are below SCAMIN.
    "$charts" "$index" --scale "$scale" --render-only --surfaces-only --dump --bounds 4.05 52.03 4.10 52.09 |
        jq -se 'def ring($k;$x;$y): any(.paths[]; .[0]==$k and
            (. as $p | any(range(1;length;2); $p[.]==$x and $p[.+1]==$y)));
          any(.[];.type=="UnsurveyedArea" and .attributes["osea:reducePattern"]==false
            and .attributes.scaleMinimum==null and ring(2;40400000;520200000) and ring(3;40700000;520500000)) and
          any(.[];.type=="LandArea" and ring(2;40700000;520500000))' >/dev/null
done
# The western edge at 4 E clips a waterway. A closed water fill is required,
# but no real shore runs down this line. The other lake has a genuine
# south bank coincident with the 52 N grid line, which must be stroked.
for scale in 5000000 1000000 350000; do
    "$charts" "$index" --scale "$scale" --surfaces-only --dump --bounds 4.01 52.13 4.02 52.14 |
        jq -se 'any(.[] | select(.type=="UnsurveyedArea") | .paths[];
          (. as $p | any(range(1;length;2);$p[.]==40000000 and $p[.+1]==521200000))) and
          all(.[] | .edges[]?; . as $p | all(range(1;length-2;2);
             $p[.]!=40000000 or $p[.+2]!=40000000)) and
          any(.[] | .edges[]?; . as $p | any(range(1;length-2;2);
             $p[.+1]==520000000 and $p[.+3]==520000000 and
             ([$p[.],$p[.+2]]|sort)==[41300000,41800000]))' >/dev/null
done
# Both local views must use the exact corrected surface.
for scale in 90000 22000 5000; do
    "$charts" "$index" --scale "$scale" --dump |
        jq -s '[.[]|select(.attributes.scaleMinimum==null)|.paths]|sort' > "$root/shore-$scale"
    expect 'length>0' "$root/shore-$scale"
    if (( scale==5000 )); then cmp "$root/shore-22000" "$root/shore-$scale"; fi
done
expect '.bands[4].above==0 and .bands[4].grid==0.25 and .detailSurface.source=="OSMSHP Full" and .broadSurface.levels==["low","medium","high"] and
        .broadSurface.toleranceDegrees==[0.0015,0.00045,0.0001125]' "$index"
reject "$charts" "$root/work/catalog.json" --catalog-only
expect '.sourceCellCount==2 and (.sourceRegions|length)==2 and
  all(.sourceRegions[]; .=="test") and (.sources.test.inputs|length)>0 and
  .coveragePolicy==3 and (.coverageEvidence|keys)==(.sourceRegions|keys) and
  all(.coverageEvidence[]; .sourceFeatures>=0 and .missingReferences>=0)' "$index"
expect '.format==7 and .schema==7 and all(.assets[]; .url|contains("tiles-europe-v7-")) and [.bands[].name]==["Overview","General","Coastal","Approach","Harbor"] and
  ([.assets[].band|values]|unique)==[1,2,3,4] and
  .publicBounds==[-45,15,75,75] and
  ([.tiles[]|select(.id|startswith("b1_"))|.id]|sort)==
    ([range(-30;60;15) as $x|range(30;75;15) as $y|"b1_\($x*10000000)_\($y*10000000).osea"]|sort) and
  ([.tiles[]|select(.id|startswith("b2_"))]|length)==162 and
  ([.tiles[]|select(.id|startswith("b4_"))|.features|length]==[2,2])' "$index"
for pair in 2000001:1 2000000:2 700001:2 700000:3 200001:3 200000:4 65001:4 65000:5 15001:5 15000:5 5000:5; do
    scale=${pair%:*}
    dir=$root/s$scale
    "$charts" "$index" --scale "$scale" --bounds 4.05 52.05 4.08 52.08 --extract "$dir" --dump |
        jq -se --argjson scale "$scale" 'length>0 and all(.[]; (.attributes.scaleMinimum//$scale)>=$scale)' >/dev/null
    [[ -n $(find "$dir" -name "b${pair#*:}_*.osea") && -z $(find "$dir" -name "b[!${pair#*:}]_*.osea") ]]
done
"$charts" "$index" --scale 1 --features-only --dump | jq -s 'sort_by(.id,.paths)' > "$root/actual"
jq '[.[]|select(.attributes.scaleMinimum)|.origin=(.origin[2]//null)]|sort_by(.id,.paths)' "$root/rows" > "$root/expected"
# Harbor keeps passage promotions even at close zoom. Only SCAMIN can
# increase. Every original path, attribute, link, source tag and timestamp survives.
jq -e --slurpfile expected "$root/expected" '
    . as $actual | $expected[0] as $source |
    length==($source|length) and all(keys[]; . as $i |
        ($actual[$i].attributes.scaleMinimum >= $source[$i].attributes.scaleMinimum) and
        ($actual[$i]|del(.attributes.scaleMinimum)) == ($source[$i]|del(.attributes.scaleMinimum)))
' "$root/actual" >/dev/null
for bad in '.tiles[-1].features=[1,2,3]' '.format=3 | .schema=3' '.tiles[0].features=3' '.tiles[-1].features=[1]' '.bands[1].above=5' '.tiles[0].id="b6_0_0.osea"' '.tiles[0].offset=1' '.assets[].url="other"'; do
    jq "$bad" "$index" > "$root/bad.json"
    reject "$charts" "$root/bad.json" --catalog-only
done
# Check the first publication with a frozen coverage baseline. Stop after
# staging the packs, restart, then repeat with no changes or uploads.
source tools/release.sh
source tests/mock-releases.sh
chart_product
public_assets "$index"
notes=$(release_notes)
for term in 'creativecommons.org/licenses/by/4.0/' 'PANGAEA.972152' 'PANGAEA.972153' 'Not for navigation' 'ODbL'; do
    [[ $notes == *"$term"* ]]
done
for field in profile attribution; do
    jq --arg key "$field" '.[$key]=""' "$index" > "$root/no-notice.json"
    reject public_assets "$root/no-notice.json"
done
jq '.localEvaluation=true' "$index" > "$root/private.json"
reject public_assets "$root/private.json"
jq '.tiles[-1].depth={source:"RWS",datum:"LAT",bytes:20,sha256:.tiles[-1].sha256}' "$index" > "$root/no-license.json"
reject public_assets "$root/no-license.json"
reject references "$root/no-license.json"
echo '{"208":[[16,17]]}' > "$OSEA_CONFIG/coverage.json"
open_release "$catalog_tag" create
publication_baseline "$root/work/catalog.json"
check_bands "$state/active.json" "$index"
(
    export OSEA_CONFIG=$root/limited
    cp -r "$config" "$OSEA_CONFIG"
    config=$OSEA_CONFIG
    echo '{"test":[[17,208],[20,208]]}' > "$config/detail-exclusions.json"
    "$exe" bands "$root/work" "$root" "$root/limited-result"
    limited=$root/limited-result/catalog.json
    "$charts" "$limited" --verify
    compare_bands "$index" "$limited"
    # A removed parent is allowed only when none of its children remain.
    jq '.sourceRegions["50000000_520000000.osea"]="test" |
        .tiles += [{"id":"b3_50000000_512500000.osea"},{"id":"b4_50000000_520000000.osea"}]' "$index" > "$root/extra.json"
    check_bands "$root/extra.json" "$limited"
    jq '.tiles |= map(select(.id|startswith("b3_")|not))' "$limited" > "$root/missing-parent.json"
    reject check_bands "$root/extra.json" "$root/missing-parent.json"
    jq '.tiles[0].sha256="changed"' "$limited" > "$root/changed-slice.json"
    reject check_bands "$index" "$root/changed-slice.json"
    jq '.tiles[0].features[0]+=1' "$limited" > "$root/changed.json"
    reject check_bands "$index" "$root/changed.json"
    bash tools/coverage-report.sh "$limited" | jq -e '.coverage.expectedCells==1 and .coverage.missingExpectedCells==0'
    reject bash tools/coverage-report.sh "$index"
    check_bands "$state/active.json" "$limited"
    reject check_bands "$state/active.json" "$index"
    expect '.sourceCellCount==1 and (.sourceRegions|keys)==["40000000_520000000.osea"]' "$limited"
    jq -e --slurpfile full "$index" '
        def broad: [.tiles[]|select(.id|startswith("b4_")|not)];
        broad==($full[0]|broad)' "$limited" >/dev/null
)
# The same input cannot change the shoreline source or the band table.
jq '.broadSurface.levels[2]="full"' "$index" > "$root/other-surface"
reject check_bands "$index" "$root/other-surface"
reject compare_bands "$root/other-surface" "$index"
jq '.bands[4].above=100' "$index" > "$root/other-table"
reject check_bands "$index" "$root/other-table"
reject compare_bands "$root/other-table" "$index"
jq 'del(.tiles[0])' "$index" > "$root/missing.json"
reject check_bands "$state/active.json" "$root/missing.json"
jq '.sourceCatalogSHA256="new" | del(.tiles[-1])' "$index" > "$root/lost-detail.json"
reject check_bands "$state/active.json" "$root/lost-detail.json"
jq '.sourceCatalogSHA256="new" | .tiles += [{id:"b4_750000000_300000000.osea"}]' "$index" > "$root/outside.json"
reject check_bands "$state/active.json" "$root/outside.json"
jq '.tiles[0].features[0]+=1' "$index" > "$root/different.json"
reject check_bands "$index" "$root/different.json"
for change in 'del(.passagePolicy)' '.coveragePolicy=2' '.format=6'; do
    jq "$change" "$index" > "$root/previous.json"
    reject check_bands "$index" "$root/previous.json"
    reject compare_bands "$root/previous.json" "$index"
done
jq '.format=6' "$index" > "$root/previous.json"
reject public_inventory "$root/previous.json"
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
(
    # Stop between the two pointers. The market has never had a client catalog.
    eval "$(declare -f write_asset | sed '1s/write_asset/write_one/')"
    write_asset() { [[ $2 != */charts.json.zst ]] || exit 77; write_one "$@"; }
    publish_snapshot "$root/result"
) && exit 1 || [[ $? == 77 ]]
[[ -f $remote/$catalog_tag/catalog.json && ! -f $remote/$catalog_tag/charts.json.zst ]]
state=$root/resumed
mkdir -p "$state/prior"
open_release "$catalog_tag" create
publication_baseline "$root/work/catalog.json"
jq -e --arg tag "$catalog_tag" '[.[$tag]|keys[]|endswith(".catalog.json")]==[true]' "$state/live" >/dev/null
publish_snapshot "$root/result"
[[ $(tail -2 "$root/uploads" | paste -sd' ') == "$catalog_tag/catalog.json $catalog_tag/charts.json.zst" ]]
[[ $(grep -Ec '\.(pack|names|waterways)$' "$root/uploads") == $(jq '.assets|length' "$index") ]]
cmp "$index" "$remote/$catalog_tag/catalog.json"
rm "$root/uploads"
# The sealed catalog serves the same charts from the same packs. It adds
# nothing a client has to trust: every file is named by its digest.
sealed=$root/result/charts.json.zst
"$charts" "$sealed" --verify
for view in "--scale 350000" "--scale 5000 --features-only"; do
    "$charts" "$index" $view --dump > "$root/plain-view" 2>/dev/null
    "$charts" "$sealed" $view --dump > "$root/sealed-view" 2>/dev/null
    [[ -s $root/plain-view ]]
    cmp "$root/plain-view" "$root/sealed-view"
done
[[ $(stat -c%s "$sealed") -lt $(($(stat -c%s "$index") / 2)) ]]
zstd -dcq "$sealed" | jq -e --slurpfile full "$index" '
    (has("sourceRegions") or has("coverageEvidence") or has("progress")|not) and .generation==$full[0].generation and
    all(.assets[]; has("square") and (has("url")|not)) and all(.tiles[]; has("offset")|not)' >/dev/null
# A client can tell an unfinished release from a whole region.
mkdir "$root/partial"
jq '.progress={complete:false,pending:["n3-e4"]}' "$index" > "$root/partial/catalog.json"
seal "$root/partial/catalog.json" "$root/partial"
"$charts" "$root/partial/charts.json.zst" --catalog-only
zstd -dcq "$root/partial/charts.json.zst" | jq -e '.progress=={complete:false}' >/dev/null
# Search and navigate without opening a chart.
"$charts" "$sealed" --find "test sea" | jq -se '.[0].names[0]=="Test Sea" and .[0].type=="SeaAreaNamedWaterArea"' >/dev/null
"$charts" "$sealed" --find "WEST li" --near 4 52 | jq -se 'length>0 and .[0].names[0]=="West Light" and .[0].object=="n8101" and .[0].type=="Landmark"' >/dev/null
reject "$charts" "$sealed" --find "WEST li" --near 4 52 extra
reject "$charts" "$sealed" --route 4 52 4.1 52 --vessel 1 1 1 1 extra
# Search and routing check the digest of every index they open.
name=$(find "$root/result" -name '*.names' | head -1)
cp "$name" "$root/names"
printf x >> "$name"
reject "$charts" "$sealed" --find "WEST li"
mv "$root/names" "$name"
"$charts" "$sealed" --route 4.15 52.13 4.32 52.18 |
    jq -e '.metres>14000 and .metres<16000 and .locks==0 and ([.legs[][1]]|unique|index("River"))!=null and (.points|first==[4.15,52.13])' >/dev/null
reject "$charts" "$sealed" --route 4.15 52.13 4.355 52.12
# A signature covers the whole catalog. OpenSSL checks it independently of
# the code that wrote it, and a changed byte or another key fails.
openssl genpkey -algorithm ed25519 -out "$root/key.pem" 2>/dev/null
openssl pkey -in "$root/key.pem" -pubout -out "$root/public.pem"
mkdir "$root/signed"
OSEA_SIGNING_KEY=$(<"$root/key.pem") seal "$index" "$root/signed"
"$charts" "$root/signed/charts.json.zst" --catalog-only
size=$(stat -c%s "$root/signed/charts.json.zst")
head -c $((size-112)) "$root/signed/charts.json.zst" > "$root/message"
tail -c 64 "$root/signed/charts.json.zst" > "$root/signature"
cmp "$root/message" "$sealed"
openssl pkeyutl -verify -pubin -inkey "$root/public.pem" -rawin -in "$root/message" -sigfile "$root/signature" >/dev/null
printf x >> "$root/message"
reject openssl pkeyutl -verify -pubin -inkey "$root/public.pem" -rawin -in "$root/message" -sigfile "$root/signature"
reject "$charts" <(cat "$sealed"; echo tail) --catalog-only
OSEA_SIGNING_KEY=broken reject seal "$index" "$root/signed"
[[ -z $(find "$state" -name 'key.*') ]]
publication_baseline "$root/work/catalog.json"
publish_snapshot "$root/result"
[[ ! -e $root/uploads ]]
# A partial multi-file upload must only retry missing companions. Restarting
# from the same inventory must not upload them again or touch the pointer.
(
    root=$root/companions
    mkdir -p "$root/files"
    source tests/mock-releases.sh
    tag=tiles-europe-v7-n45-e0
    open_release "$tag" create
    for n in {1..35}; do
        printf '%s' "$n" > "$root/sample"
        h=$(hash_file "$root/sample")
        mv "$root/sample" "$root/files/$h.depth.pack"
        echo "$h ${#n}"
    done | jq -Rn --arg tag "$tag" '{($tag):[inputs|split(" ")|
        {key:(.[0]+".depth.pack"),value:{sha256:.[0],bytes:(.[1]|tonumber)}}]|from_entries}' > "$state/next"
    # Simulate interruption after the first file in the second batch.
    gh() {
        if [[ $1 == release && $2 == upload ]]; then
            echo "$(($#-5))" >> "$root/batches"
            if [[ $# == 8 ]]; then
                mock_gh release upload "$3" "$4" --repo "$repo"
                return 1
            fi
        fi
        mock_gh "$@"
    }
    stage_release "$tag" "$root/files"
    verify_inventory "$state/next"
    stage_release "$tag" "$root/files"
    [[ $(wc -l < "$root/uploads") == 35 && $(sort -u "$root/uploads" | wc -l) == 35 ]]
    [[ $(paste -sd, "$root/batches") == 32,3,1,1 ]]
    # A guarded failure must name the operation even when ERR is suppressed.
    (
        echo '{}' > "$state/assets/$tag"
        gh() { return 1; }
        inventory() { return 4; }
        if stage_release "$tag" "$root/files" 2>"$root/error"; then exit 1; fi
        grep -Eq "release.sh:[0-9]+ in stage_release [(]inventory $tag[)]" "$root/error"
    )
    inventory "$tag"
    first=$(head -1 "$root/uploads")
    # GitHub can reserve the final byte count before accepting any content.
    # Only an unfinished upload without a digest may be removed, and its
    # individual asset record must still agree with the cached inventory.
    # Every market recovers this way, not only Europe.
    uploaded=35
    for market in europe australia; do (
        key=${first#*/}
        path=$root/files/$key
        id=$(stat -c%i "$remote/$first")
        bytes=$(stat -c%s "$path")
        jq --arg k "$key" '.[$k] |= (.state="starter" | .digest=null)' \
            "$state/assets/$tag" > "$root/reserved"
        cp "$root/reserved" "$state/assets/$tag"
        api() {
            if [[ $1 == "releases/assets/$id" && $# == 1 ]]; then
                jq --arg k "$key" '.[$k]+{name:$k}' "$root/current"
            else
                mock_gh api "repos/$repo/$1" "${@:2}"
            fi
        }
        for change in '.state="uploaded"' '.digest="sha256:unexpected"' '.size+=1' '.id+=1'; do
            jq --arg k "$key" ".[\$k] |= ($change)" "$root/reserved" > "$root/current"
            reject write_asset "$tag" "$path"
            [[ $(stat -c%i "$remote/$first") == "$id" ]]
        done
        cp "$root/reserved" "$root/current"
        write_asset "$tag" "$path"
        verify_inventory "$state/next"
        [[ $(wc -l < "$root/uploads") == $((uploaded + 1)) && $(stat -c%s "$remote/$first") == "$bytes" ]]
    ); uploaded=$((uploaded + 1)); done
    market=europe
    echo broken > "$remote/$first"
    inventory "$tag"
    reject stage_release "$tag" "$root/files"
    [[ $(cat "$remote/$first") == broken && ! -e $remote/$tag/catalog.json ]]
)
# Several releases fill at the same time. A failure in one names it and stops
# the publication, and a restart uploads only what is missing.
(
    root=$root/areas
    mkdir -p "$root/files" "$root/busy"
    source tests/mock-releases.sh
    for n in {1..12}; do
        printf '%s' "$n" > "$root/sample"
        h=$(hash_file "$root/sample")
        mv "$root/sample" "$root/files/$h.pack"
        echo "tiles-europe-v7-n45-e$((n % 6 * 15)) $h ${#n}"
    done | jq -Rn '[inputs|split(" ")] | group_by(.[0]) | map({key:.[0][0],
        value:(map({key:(.[1]+".pack"),value:{sha256:.[1],bytes:(.[2]|tonumber)}})|from_entries)}) | from_entries' > "$state/next"
    jq -r 'keys[]' "$state/next" > "$state/tags"
    while read -r tag; do open_release "$tag" create; done < "$state/tags"
    bad=tiles-europe-v7-n45-e30
    gh() {
        if [[ $1 == release ]]; then
            touch "$root/busy/$3"
            ls "$root/busy" | wc -l >> "$root/peak"
            command sleep .2
            rm "$root/busy/$3"
            [[ $3 != "$bad" ]] || return 1
        fi
        mock_gh "$@"
    }
    if stage_releases "$root/files" 2>"$root/log"; then exit 1; fi
    grep -q "Could not fill $bad" "$root/log"
    [[ $(sort -n "$root/peak" | tail -1) == 3 ]]
    bad=none
    stage_releases "$root/files" 2>/dev/null
    [[ $(wc -l < "$root/uploads") == 12 && $(sort -u "$root/uploads" | wc -l) == 12 ]]
    # Known inventories are kept, and unknown ones are read from the server.
    rm -r "$state/assets" "$state/ids"
    verify_inventory "$state/next"
)
# Uploads share an hourly allowance with every other workflow. A publisher waits
# for the reset instead of failing, in every market.
(
    root=$root/quota
    mkdir -p "$root/files"
    source tests/mock-releases.sh
    market=australia
    tag=tiles-australia-v7-s45-e150
    open_release "$tag" create
    for n in {1..100}; do
        printf '%s' "$n" > "$root/sample"
        h=$(hash_file "$root/sample")
        mv "$root/sample" "$root/files/$h.depth.pack"
        echo "$h ${#n}"
    done | jq -Rn --arg tag "$tag" '{($tag):[inputs|split(" ")|
        {key:(.[0]+".depth.pack"),value:{sha256:.[0],bytes:(.[1]|tonumber)}}]|from_entries}' > "$state/next"
    gh() {
        local left cost=1
        left=$(<"$root/left")
        if [[ $2 == rate_limit ]]; then echo "$left $(($(date +%s) + 600)) 1000"; return; fi
        if [[ $1 == release ]]; then cost=$(($# - 4)); echo "$(($# - 5))" >> "$root/batches"; fi
        if (( left < cost )); then echo refused >> "$root/refused"; return 1; fi
        echo $((left - cost)) > "$root/left"
        mock_gh "$@"
    }
    sleep() {
        if (( $1 > 500 )); then echo "$1" >> "$root/waits"; echo 1000 > "$root/left"; fi
    }
    echo 250 > "$root/left"
    stage_release "$tag" "$root/files" 2>"$root/log"
    verify_inventory "$state/next"
    [[ $(paste -sd, "$root/batches") == 32,32,32,4 && ! -e $root/refused ]]
    [[ $(wc -l < "$root/waits") == 1 && $(sort -u "$root/uploads" | wc -l) == 100 ]]
    grep -q '^184 GitHub API requests left. Waiting' "$root/log"
    # A lookup refused at zero also waits, then succeeds.
    echo 0 > "$root/left"
    inventory "$tag" 2>/dev/null
    [[ $(wc -l < "$root/waits") == 2 && $(wc -l < "$root/refused") == 1 ]]
    # An unreadable allowance must not hold anything up.
    gh() { echo '{"message":"unavailable"}'; return 1; }
    await_quota 150
    [[ $(wc -l < "$root/waits") == 2 ]]
)
# A successful receipt applies only to the exact working and public inputs.
sha=$(hash_file "$root/work/catalog.json")
jq '.progress = {complete:true,pending:[]}' "$index" > "$root/complete.json"
printf '%s %s %s\n' "$GITHUB_SHA" "$sha" "$(hash_file "$root/complete.json")" > "$root/receipt"
frozen_coverage > "$root/frozen.json"
# A PR uses the verified live source intersection, not the future full
# footprint. The production check must still reject the missing new cell.
echo '{"208":[[16,18]]}' > "$OSEA_CONFIG/coverage.json"
frozen_coverage > "$root/expanded.json"
reject check_coverage "$root/expanded.json" "$root/work/catalog.json"
preview_coverage "$root/expanded.json" "$root/work/catalog.json" > "$root/preview.json"
cmp "$root/frozen.json" "$root/preview.json"
check_coverage "$root/preview.json" "$root/work/catalog.json"
check_bands "$root/preview.json" "$index"
reject check_bands "$root/expanded.json" "$index"
echo '{"208":[[16,17]]}' > "$OSEA_CONFIG/coverage.json"
published_bands "$sha" "$root/complete.json" "$root/frozen.json" "$root/receipt"
reject published_bands "other" "$root/complete.json" "$root/frozen.json" "$root/receipt"
reject published_bands "$sha" "$root/missing.json" "$root/frozen.json" "$root/receipt"
GITHUB_SHA=other reject published_bands "$sha" "$root/complete.json" "$root/frozen.json" "$root/receipt"
compare_bands "$index" "$index" | grep -q 'Identical catalog'
reject compare_bands "$index" "$root/different.json"
compare_bands "$index" "$root/lost-detail.json" | grep -q 'packs changed'
# A delayed retry cannot roll back a newer working snapshot even when
# every source cell is present and the saved candidate verifies.
(
    open_release "$build_tag" create
    cp "$root/work/catalog.json" "$remote/$build_tag/$sha.catalog.json"
    cp "$root/work/catalog.json" "$remote/$build_tag/catalog.json"
    require_current_input "$root/work/catalog.json"
    cp "$root/complete.json" "$remote/$build_tag/catalog.json"
    reject require_current_input "$root/work/catalog.json"
    cp "$root/work/catalog.json" "$remote/$build_tag/catalog.json"
)

# A duplicate trigger must be decidable without the compiler or generator.
# Each check reads fresh release metadata, including the pack digests.
(
    exe="$root/no-native-tools"
    probe() (
        state=$(mktemp -d "$root/probe.XXXXXX")
        unchanged_bands "$root/receipt"
    )
    active=$remote/$public_tag/catalog.json
    cp "$root/complete.json" "$active"
    immutable=$remote/$public_tag/$(hash_file "$active").catalog.json
    cp "$active" "$immutable"
    probe
    GITHUB_SHA=other reject probe
    mv "$immutable" "$root/saved.json"
    reject probe
    mv "$root/saved.json" "$immutable"
    pack=$(jq -r '.assets | to_entries[0].value.url | split("/")[-2:] | join("/")' "$active")
    cp "$remote/$pack" "$root/saved.pack"
    echo corrupt > "$remote/$pack"
    reject probe
    mv "$root/saved.pack" "$remote/$pack"
    cp "$root/lost-source.json" "$remote/$build_tag/catalog.json"
    reject probe
    cp "$root/work/catalog.json" "$remote/$build_tag/catalog.json"
    probe
    cp "$index" "$active"
    reject probe
)

# Dense waterfront rows, a sparse pair, and two pairs separated by
# approximately 99 and 101 m between walls at 52 degrees north.
mkdir "$root/urban"
fixture=$root/urban
awk '
function house(id,x,y,type,    j,width) {
    width=(id==9611 ? .00012 : .00016)
    for(j=0;j<4;j++)
        printf "<node id=\"%d\" version=\"1\" lon=\"%.7f\" lat=\"%.7f\"/>\n",
            id*10+j,x-(j>=2)*width,y+(j==1 || j==2)*.000043
    printf "<way id=\"%d\" version=\"1\"><tag k=\"building\" v=\"%s\"/>",id,type
    if (id==9005) print "<tag k=\"amenity\" v=\"place_of_worship\"/>"
    if (id==9006) print "<tag k=\"man_made\" v=\"observatory\"/>"
    if (id==9007) print "<tag k=\"shop\" v=\"convenience\"/>"
    if (id==9001) print "<tag k=\"office\" v=\"government\"/><tag k=\"admin_level\" v=\"2\"/>"
    if (id==9002) print "<tag k=\"theatre:genre\" v=\"philharmonic\"/>"
    if (id==9208) print "<tag k=\"amenity\" v=\"hospital\"/><tag k=\"addr:street\" v=\"Private\"/>"
    if (id==9300) print "<tag k=\"tourism\" v=\"museum\"/>"
    if (id==9600) print "<tag k=\"tourism\" v=\"gallery\"/>"
    for(j=0;j<=4;j++) printf "<nd ref=\"%d\"/>",id*10+(j%4)
    print "</way>"
}
BEGIN {
    print "<osm version=\"0.6\">"
    # One POI in 9000, one in the gap between 9000 and 9100.
    print "<node id=\"8001\" version=\"1\" lon=\"4.19980\" lat=\"52.17002\"><tag k=\"tourism\" v=\"museum\"/><tag k=\"name\" v=\"Museum\"/></node>"
    print "<node id=\"8002\" version=\"1\" lon=\"4.19972\" lat=\"52.17002\"><tag k=\"amenity\" v=\"bank\"/></node>"
    # The campus covers 9003 but only clips 9004.
    print "<node id=\"8101\" version=\"1\" lon=\"4.19971\" lat=\"52.17021\"/>"
    print "<node id=\"8102\" version=\"1\" lon=\"4.19994\" lat=\"52.17021\"/>"
    print "<node id=\"8103\" version=\"1\" lon=\"4.19994\" lat=\"52.17032\"/>"
    print "<node id=\"8104\" version=\"1\" lon=\"4.19971\" lat=\"52.17032\"/>"
    print "<way id=\"8100\" version=\"1\"><nd ref=\"8101\"/><nd ref=\"8102\"/><nd ref=\"8103\"/><nd ref=\"8104\"/><nd ref=\"8101\"/></way>"
    print "<relation id=\"8100\" version=\"1\"><member type=\"way\" ref=\"8100\" role=\"outer\"/><tag k=\"type\" v=\"multipolygon\"/><tag k=\"amenity\" v=\"university\"/></relation>"
    for(r=0;r<3;r++)
        for(i=0;i<16;i++)
            house(9000+r*100+i,4.19990-r*.00021,52.17+i*.000075,
                  r==2 && i==8 ? "yes" : (r==1 && i==2 ? "tower" : "house"))
    house(9300,4.19990,52.06,"yes")
    house(9301,4.19955,52.06,"yes")
    house(9600,4.19990,52.09,"yes")
    house(9601,4.19955,52.09,"school")
    house(9650,4.19990,52.10,"house")
    house(9651,4.19990,52.100933,"house")
    house(9660,4.19990,52.11,"house")
    house(9661,4.19990,52.110951,"house")
    # A neighbour outside the 50 m shoreline band still counts.
    house(9670,4.19990,52.12,"house")
    house(9671,4.19900,52.12,"house")
    # A small qualifying building survives the publication size filter.
    house(9611,4.19990,52.15,"library")
    for(i=0;i<3;i++) {
        id=9800+i
        for(j=0;j<2;j++)
            printf "<node id=\"%d\" version=\"1\" lon=\"4.1998\" lat=\"%.7f\"/>\n",
                id*10+j,52.13+i*.001+j*.0005
        printf "<way id=\"%d\" version=\"1\"><nd ref=\"%d\"/><nd ref=\"%d\"/><tag k=\"highway\" v=\"service\"/>",id,id*10,id*10+1
        if (i==0) printf "<tag k=\"official_name\" v=\"Harbor Service Road\"/>"
        if (i==1) printf "<tag k=\"ref:local\" v=\"Q7\"/>"
        print "</way>"
    }
    print "</osm>"
}' > "$fixture/blocks.osm"
window urban-test blocks
rows '[.[]|select(.type=="Building")]|length==14'
rows 'INDEX(.[];.id) as $m | $m["w9000/Building"].source=={"building":"house"} and $m["w9208/Building"].source=={"building":"yes","amenity":"hospital"}'
rows '[.[]|select(.type=="Road")]|length==3'
"$exe" pack "$out" "$root/urban-work" test
"$exe" bands "$root/urban-work" "$root" "$root/urban-bands"
next=$root/urban-bands/catalog.json
"$charts" "$next" --verify
for scale in 16000 5000; do
    "$charts" "$next" --features-only --scale "$scale" --dump |
      jq -se --argjson scale "$scale" '([.[]|select(.type=="Building")|.id]|sort) ==
        (([9000,9001,9002,9003,9005,9006,9102,9208,9300,9600,9601,9660,9661] + (if $scale<12000 then [9611] else [] end))|sort|map("w\(.)/Building"))' >/dev/null
done
"$charts" "$next" --features-only --scale 1 --dump |
    jq -se '[.[]|select(.type=="Road")|.id]|sort==["w9800/Road","w9801/Road"]' >/dev/null
expect '.frontagePolicy==2 and ([.tiles[].omittedContext|numbers]==[1]) and
    all(.tiles[]|select(.id|startswith("b4_")); (.features|length)==2)' "$next"
"$charts" "$next" --scale 5000 --extract "$root/local" --surfaces-only
[[ -n $(find "$root/local" -name "b5_*.osea") && -z $(find "$root/local" -name "b6_*.osea") ]]
check_bands "$next" "$next"
jq '(.tiles[]|select(.omittedContext)) |= (.features[-1]-=1 | .omittedContext+=1)' "$next" > "$root/drift.json"
reject check_bands "$next" "$root/drift.json"

# Exercise both sides of the western cutoff with real generated source
# cells. The working pack still contains both slices and remains verified.
fixture=tests/fixtures
setup '[-45.10,52.01,-44.90,52.20]' -46 51 -44.95 53
window edge harbour
"$exe" pack "$out" "$root/edge-work" test
expect '(.tiles|length)==2' "$root/edge-work/catalog.json"
"$exe" bands "$root/edge-work" "$root" "$root/edge-bands"
expect '.sourceCellCount==1 and (.sourceRegions|keys)==["-450000000_520000000.osea"] and
    ([.tiles[]|select(.id|startswith("b1_"))]|length)==19 and
    [.tiles[]|select(.id|test("^b[3-5]_"))|.id] ==
    ["b3_-450000000_512500000.osea","b4_-450000000_520000000.osea"]' "$root/edge-bands/catalog.json"

# Regional extracts can hold different parts of one limit and give it a label
# point each. Only one cell may label it in any band, whether the claims share
# a Coastal tile or lie in separate 15 degree partitions.
setup '[14.51,54.26,14.74,54.49]' 10 50 11 51
fixture=$root/limits
mkdir "$fixture"
n=0
for lon in 14.5 14.75 15; do
    n=$((n + 1))
    jq -nr --argjson n "$n" --argjson x "$lon" '
        "<osm version=\"0.6\">",
        (range(3)|"<node id=\"\($n*10+.)\" version=\"1\" lon=\"\($x+0.05+.*0.06)\" lat=\"54.3\(.)\"/>"),
        "<way id=\"\($n)\" version=\"1\">\([range(3)|"<nd ref=\"\($n*10+.)\"/>"]|add)</way>",
        "<relation id=\"900\" version=\"1\">\([1,2,3|"<member type=\"way\" ref=\"\(.)\" role=\"outer\"/>"]|add)",
        "<tag k=\"type\" v=\"boundary\"/><tag k=\"boundary\" v=\"maritime\"/><tag k=\"border_type\" v=\"territorial\"/></relation></osm>"
        ' > "$fixture/limit$n.osm"
done
jq '.regions={
    test:{view:[14.51,54.26,14.74,54.49]},
    middle:{view:[14.76,54.26,14.99,54.49]},
    east:{view:[15.01,54.26,15.24,54.49]}}' "$OSEA_CONFIG/europe.json" > "$root/three.json"
mv "$root/three.json" "$OSEA_CONFIG/europe.json"
jq --arg a "$(sha256sum "$fixture/limit1.osm" | cut -d' ' -f1)" --arg b "$(sha256sum "$fixture/limit2.osm" | cut -d' ' -f1)" \
    --arg c "$(sha256sum "$fixture/limit3.osm" | cut -d' ' -f1)" '.regions |
    .test.inputs=[{file:"limits/limit1.osm",sha256:$a}] |
    .middle.inputs=[{file:"limits/limit2.osm",sha256:$b}] |
    .east.inputs=[{file:"limits/limit3.osm",sha256:$c}]' "$OSEA_CONFIG/europe.json" > "$root/lock.json"
"$exe" windows "$root" "$root/limit-cells"
"$exe" pack "$root/limit-cells" "$root/limit-work"
expect '[.tiles[].limitLabels|select(.==["r900/TerritorialSeaArea"])]|length==3' "$root/limit-work/catalog.json"
"$exe" bands "$root/limit-work" "$root" "$root/limit-bands"
for part in 0 1 2; do
    "$exe" bands "$root/limit-work" "$root" "$root/limit-part-$part" 2 "$part" 3
done
"$exe" join-bands "$root/limit-work/catalog.json" "$root/limit-merged" "$root"/limit-part-*/catalog.json
cmp "$root/limit-bands/catalog.json" "$root/limit-merged/catalog.json"
for scale in 4000000 1000000 350000 90000 15000; do
    "$charts" "$root/limit-bands/catalog.json" --features-only --scale "$scale" --dump |
        jq -s . > "$root/limit-rows"
    expect '[.[]|select(.id=="r900/TerritorialSeaArea")]|length>=2 and
        ([.[]|select(.owner)|.anchor]|length==1 and .[0][0]>145000000 and .[0][0]<147500000)' "$root/limit-rows"
done
fixture=tests/fixtures

# The public limit is exactly 75° N. A working Arctic cell must not become
# a logical detail view, even when its source was successfully generated.
setup '[15.01,74.90,15.20,75.10]' 14 74 16 76
window north harbour
"$exe" pack "$out" "$root/north-work" test
"$exe" bands "$root/north-work" "$root" "$root/north-bands"
expect '.sourceCellCount==1 and (.sourceRegions|keys)==["150000000_747500000.osea"] and
    all(.tiles[]; .display[1]<75)' "$root/north-bands/catalog.json"
