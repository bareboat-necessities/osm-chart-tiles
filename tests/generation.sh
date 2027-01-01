#!/usr/bin/env bash
# Copyright (c) 2026 Mikhail Grushinskiy
source tests/common.sh
# The original mask excludes no coast-grid cells. The high-resolution
# mask can also exclude inland cells inside the old one-cell buffer.
jq -e --slurpfile coast config/coast-grid.json --slurpfile grid config/coverage.json \
    --slurpfile areas config/inland-destinations.json '
    ([$coast[0].coverage[][1][] | . as [$y,$a,$b] | range($a;$b) as $x | [$x,$y] | tostring] | INDEX(.)) as $shore |
    ([.[][]|tostring]|INDEX(.)) as $cuts |
    (.DEU|length)==171 and (.RUS|length)==555 and all(.RUS[]; .[0]>=180) and
    (.inland|length)==44 and (.interior|length)==3623 and
    ([.[][]]|unique|length)==4393 and
    ([.interior[] | select($shore[tostring]!=null)]|length)==754 and
    # Port and inland controls remain distinct from the offshore overview.
    # Use longitude and latitude so west-of-Greenwich cells round down.
    all([[-2.29,53.47],[-6.26,53.35],[9.99,53.55],[10.01,53.53],[8.80,53.08],
         [10.69,53.87],[13.39,52.52],[6.75,51.45],[4.35,50.86],[3.74,51.06],
         [3.22,51.21],[-6.01,37.37],[12.47,41.89],[20.45,44.82],[23.76,61.5]][];
        map(.*4|floor) as [$x,$y] | $cuts[[$x,$y]|tostring]==null and
        any($grid[0][$y|tostring][]; .[0]<=$x and $x<=.[1])) and
    # Gdańsk approaches, lower Vistula, Warsaw, Giżycko and Mikołajki.
    all([[75,219],[75,215],[84,208],[87,216],[86,215]][]; . as [$x,$y] |
        $cuts[tostring]==null and any($grid[0][$y|tostring][]; .[0]<=$x and $x<=.[1])) and
    # The Oslofjord comparison crosses the eastern shore at 10.75 E.
    all([[42,237],[43,237],[42,238],[43,238]][]; . as [$x,$y] |
        $cuts[tostring]==null and any($grid[0][$y|tostring][]; .[0]<=$x and $x<=.[1])) and
    all($areas[0][][]; . as [$x,$y] | $cuts[tostring]==null and
        any($grid[0][$y|tostring][]; .[0]<=$x and $x<=.[1])) and
    all(del(.interior)[][]; $shore[tostring]==null) and
    all([[19,209],[49,181],[99,240],[100,240],[0,206],[114,181],[117,181],
         [120,239],[129,186],[38,216],[57,214]][]; $cuts[tostring]==null) and
    all(.[][]; . as [$x,$y] |
        any($grid[0][$y|tostring][]; .[0]<=$x and $x<=.[1]))
' config/detail-exclusions.json >/dev/null
# Keep the baseline fixture independent of the live additive inventories.
for addition in inland-additions supplemental; do
    if [[ -f "$OSEA_CONFIG/$addition.json" ]]; then
        mv "$OSEA_CONFIG/$addition.json" "$root/actual-$addition.json"
    fi
done
plan=$root/plan.json
regional=$root/regions.json
"$exe" plan "$plan" "$regional"
"$exe" regions "$plan" "$root/checked.json"
cmp "$regional" "$root/checked.json"
jq 'del(.routingFormat)' "$plan" > "$root/unversioned"
reject "$exe" regions "$root/unversioned" "$root/checked.json"
jq 'del(.translationSha256,.bindingIndex,.roadMetres,.shoreMetres)' "$plan" > "$root/incomplete"
reject "$exe" regions "$root/incomplete" "$root/checked.json"
expect '(.jobs|length)==511 and (.sources|length)==133 and
  ([.jobs[].cells[][0]] as $owners | ($owners|unique|length)==9447 and ($owners|length)==9447 and all($owners[]; .[1]<300) and
  all([[30.36,59.93],[31.6,60.75],[28.18,59.3],[35.4,61.7],[37.62,55.75],[49.1,55.79],
       [19.05,47.50],[6.96,50.94],[-9.14,38.7],[24.96,60.15],[1.31,51.12],[12.34,45.43],
       [30.74,46.48]][];map(.*4|floor) as $key|$owners|index([$key])))' "$regional"
jq '.sources.malta="https://example.com/invalid-261101.osm.pbf"' "$plan" > "$root/wrong"
reject "$exe" regions "$root/wrong" "$root/checked.json"
cmp "$regional" "$root/checked.json"
jq 'del(.routingFormat)' "$plan" > "$root/unversioned"
reject "$exe" regions "$root/unversioned" "$root/checked.json"
jq '.sources|with_entries(.key="pbf-"+.key|.value={id:17,digest:"sha256:fixture"})' "$plan" > "$root/all"
echo '{"done":{},"gaps":{}}' > "$root/none"
# One machine per region, then 16 machines share all of them evenly.
"$exe" ready "$regional" "$root/all" "$root/none" 511 1 > "$root/hands"
expect '([.[].members[]]|unique|length)==511 and ([.[].cells]|add)==9447' "$root/hands"
"$exe" ready "$regional" "$root/all" "$root/none" 16 511 > "$root/hands"
expect 'length==16 and ([.[].members[]]|unique|length)==([.[].members[]]|length) and
    ([.[].cells]|add)>9400 and ([.[].cells]|max)<=591' "$root/hands"
echo '{"pbf-malta":{"id":42,"digest":"x"}}' > "$root/one"
"$exe" ready "$regional" "$root/one" "$root/none" 32 48 > "$root/hands"
expect 'length==1 and .[0].artifacts=={malta:{id:42,digest:"x"}}' "$root/hands"
# The only free machine takes a two-cell gap ahead of a larger refresh.
echo '{"jobs":{"refresh":{"inputs":["malta"],"cells":[1,2,3,4]},"gap":{"inputs":["malta"],"cells":[1,2]},"finished":{"inputs":["malta"],"cells":[1,2,3]}}}' > "$root/jobs"
echo '{"done":{"finished":true},"gaps":{"gap":2}}' > "$root/work"
"$exe" ready "$root/jobs" "$root/one" "$root/work" 1 48 > "$root/hands"
expect 'length==1 and .[0].key=="gap" and .[0].members==["gap","refresh"]' "$root/hands"
"$exe" ready "$root/jobs" "$root/one" "$root/work" 0 48 > "$root/hands"
expect 'length==0' "$root/hands"
# The size of the previous charts counts, not the number of cells. Nobody gets
# more than a share of the work left, except for one region above that. A small
# region joins the machine that reads its extract. The rest waits for a machine.
jq -n '
    def region($k): {inputs:[$k],cells:[[[0,0],[$k]]]};
    {jobs:{city:region("a"),coast:region("b"),islet:region("a"),plain:region("b"),waits:region("c")}}' > "$root/jobs"
echo '{"done":{},"gaps":{},"costs":{"city":400000000,"coast":80000000,"islet":1000000,"plain":70000000,"waits":9000000}}' > "$root/work"
echo '{"pbf-a":{"id":1,"digest":"x"},"pbf-b":{"id":2,"digest":"y"}}' > "$root/two"
"$exe" ready "$root/jobs" "$root/two" "$root/work" 2 48 > "$root/hands"
expect 'map(.members)==[["city"],["coast","islet"]] and (.[1].artifacts|keys)==["a","b"]' "$root/hands"
"$exe" ready "$root/jobs" "$root/two" "$root/work" 3 48 > "$root/hands"
expect 'map(.members)==[["city"],["coast"],["plain","islet"]]' "$root/hands"
# Discovery is deterministic and sparse. An Arctic seamark and an ordinary
# stream must not create detail cells. The independent snapshot must preserve
# all existing regional job names and source ordinals.
pbf discovery discovery
"$exe" discover "$root/discovery.osm.pbf" "$root/discovery.json"
expect '(.cells|map(.[0])) as $c |
    ($c|index([[-160,168]]))!=null and ($c|index([[60,300]]))==null and
    ($c|index([[16,204]]))!=null and ($c|index([[18,204]]))!=null and
    ($c|index([[24,208]]))==null and ($c|index([[32,208]]))!=null and
    ($c|index([[19,204]]))!=null and ($c|index([[40,208]]))==null and
    ($c|index([[36,208]]))==null and
    ($c|index([[18,206]]))==null and ($c|index([[20,207]]))!=null and
    ($c|index([[48,208]]))!=null' "$root/discovery.json"
bash tools/prepare-supplement.sh "$root/discovery.osm.pbf" https://example.com/snapshot.osm.pbf "$root/supplement"
jq -e --slurpfile discovered "$root/discovery.json" '.cells==$discovered[0].cells and .url=="https://example.com/snapshot.osm.pbf"' "$root/supplement/supplemental.json" >/dev/null
bash tools/prepare-supplement.sh --maritime-only "$root/discovery.osm.pbf" https://example.com/maritime.osm.pbf "$root/maritime"
expect '.cells==[[[-160,168],2]] and .ingest.rejected=={}' "$root/maritime/supplemental.json"
bash tools/prepare-supplement.sh --maritime-only --preclipped "$root/discovery.osm.pbf" https://example.com/preclipped.osm.pbf "$root/preclipped"
expect '.cells==[[[-160,168],2]] and .ingest.rejected=={}' "$root/preclipped/supplemental.json"
bash tools/prepare-supplement.sh --maritime-only --preclipped --omit-relations "$root/discovery.osm.pbf" https://example.com/ways.osm.pbf "$root/ways"
expect '.cells==[[[-160,168],2]] and .selection.relations==false and .ingest.rejected=={}' "$root/ways/supplemental.json"
cp "$root/supplement/supplemental.json" "$OSEA_CONFIG/supplemental.json"
"$exe" plan "$root/supp-plan" "$root/supp-regions"
"$exe" regions "$root/supp-plan" "$root/supp-checked"
cmp "$root/supp-regions" "$root/supp-checked"
jq -e --slurpfile prior "$regional" '
    . as $p | $prior[0] as $old |
    ($p.sourceOrder[:-1]==$old.sourceOrder) and
    ($p.sourceOrder[-1]=="planet-maritime") and
    all($old.jobs|keys[]; $p.jobs[.]!=null) and
    any($p.jobs[].cells[]; .[0]==[-160,168] and .[1]==["planet-maritime"])
' "$root/supp-regions" >/dev/null
rm "$OSEA_CONFIG/supplemental.json"
# New inland grid cells use independent stable jobs, keeping old region IDs
# and their assigned cells unchanged.
jq '{policySha256,coverage:[[[ "saarland" ],[[198,28,29]]]]}' "$OSEA_CONFIG/inland-grid.json" > "$OSEA_CONFIG/inland-additions.json"
"$exe" plan "$root/added-plan" "$root/added-regions"
"$exe" regions "$root/added-plan" "$root/added-checked"
cmp "$root/added-regions" "$root/added-checked"
jq -e --slurpfile prior "$regional" '
    . as $p | $prior[0] as $old |
    ($p.sourceOrder==$old.sourceOrder) and
    all($old.jobs|keys[]; $p.jobs[.]==$old.jobs[.]) and
    any($p.jobs|to_entries[]; (.key|startswith("inland-added-")) and
         any(.value.cells[]; .[0]==[28,198] and .[1]==["saarland"]))
' "$root/added-regions" >/dev/null
rm "$OSEA_CONFIG/inland-additions.json"
# Check the real manifests separately, including the publication floor.
if [[ -f "$root/actual-inland-additions.json" || -f "$root/actual-supplemental.json" ]]; then
    for addition in inland-additions supplemental; do
        if [[ -f "$root/actual-$addition.json" ]]; then
            cp "$root/actual-$addition.json" "$OSEA_CONFIG/$addition.json"
        fi
    done
    "$exe" plan "$root/actual-plan" "$root/actual-regions"
    "$exe" regions "$root/actual-plan" "$root/actual-checked"
    cmp "$root/actual-regions" "$root/actual-checked"
    jq -e --slurpfile prior "$regional" --slurpfile coverage "$OSEA_CONFIG/coverage.json" \
        --slurpfile controls "$OSEA_CONFIG/europe.json" '
        . as $p | $prior[0] as $old |
        ([.jobs[].cells[][0]]|sort) as $cells |
        ($controls[0].regions.offshore.view|map(.*4)) as [$x0,$y0,$x1,$y1] |
        ($p.sourceOrder[0:($old.sourceOrder|length)]==$old.sourceOrder) and
        all($old.jobs|keys[]; . as $key |
            ($p.jobs[$key].cells|map(.[0]))==($old.jobs[$key].cells|map(.[0]))) and
        ([$cells[],(range($x0;$x1) as $x | range($y0;$y1) as $y | [$x,$y])]|sort) ==
        ([$coverage[0]|to_entries[]|(.key|tonumber) as $y|.value[]|
            range(.[0];.[1]+1) as $x|[$x,$y]]|sort) and
        all($cells[]; .[1]<300)
    ' "$root/actual-regions" >/dev/null
    if [[ -f "$root/actual-supplemental.json" ]]; then
        jq -e --slurpfile extra "$root/actual-supplemental.json" '
            # Keep maritime ownership while sharing the regional shoreline.
            any(.jobs["inland-planet-maritime-023"].cells[];
                .[0]==[-72,253] and .[1]==["iceland","planet-maritime"]) and
            any(.jobs["inland-planet-maritime-043"].cells[];
                .[0]==[-35,210] and .[1]==["ireland-and-northern-ireland","planet-maritime"]) and
            .supplemental.sha256==$extra[0].sha256 and
            .supplemental.date==$extra[0].ingest.date and
            any(.jobs[].cells[]; .[1]==["planet-maritime"])
        ' "$root/actual-regions" >/dev/null
    fi
    # The remaining synthetic tests construct their own region and sources.
    for addition in inland-additions supplemental; do
        if [[ -f "$OSEA_CONFIG/$addition.json" ]]; then
            rm "$OSEA_CONFIG/$addition.json"
        fi
    done
fi
setup '[0,0,0.5,0.25]' -1 -1 1 0.125
cat > "$plan" <<'EOF'
{"policy":{"contextDegrees":0.06},"sourceOrder":["a","b"],"sources":{"a":"old","b":"new"},"jobs":{"0":{"inputs":["a","b"],"cells":[[[0,0],["a","b"]],[[1,0],["a","b"]]]}}}
EOF
pbf original a
jq 'del(.sourceOrder)' "$plan" > "$root/no-order"
reject "$exe" route "$root/no-order" a "$root/a.osm.pbf" "$root"
"$exe" route "$plan" a "$root/a.osm.pbf" "$root"
for mode in moved removed; do
    pbf "$mode" b
    "$exe" route "$plan" b "$root/b.osm.pbf" "$root"
    "$exe" build "$plan" 0 "$root" "$root" "$root/out" 2
    dump "$root/out"
    if [[ $mode == moved ]]; then
        rows '[.[]|select(.origin!=null and .origin!=[])]|
            (map(.id|split("/")[0])|unique)==["n2","r20","w10"] and
            all(.[];.origin[0]==2 and .anchor[0]<2000000)'
    else
        rows 'all(.[];.origin==null or .origin==[])'
    fi
done
pbf nested_dock b
jq '.jobs["0"].inputs=["b"]|.jobs["0"].cells=[[[0,0],["b"]]]' "$plan" > "$root/dock"
"$exe" route "$root/dock" b "$root/b.osm.pbf" "$root"
"$exe" group "$root/dock" "$root" "$root" "$root/dock-out" 0
dump "$root/dock-out"
rows 'any(.[];.id=="r21/DockArea" and [.paths[][0]]==[2,3])'
printf X >> "$root/b.0.0.route.zst"
reject "$exe" build "$root/dock" 0 "$root" "$root" "$root/error" 1
test -s "$root/error/worker-0.failure.txt"
reject "$exe" group "$root/dock" "$root" "$root" "$root/group-error" 0
grep -q 'corrupt routed bin' "$root/group-error/worker-0.failure.txt"
reject "$exe" build "$root/absent-plan" 0 "$root" "$root" "$root/plan-error" 1
grep -q 'cannot read.*absent-plan' "$root/plan-error/worker-0.failure.txt"

# Exercise the actual PBF admission gate, routing, clipping and reader.
jq -s '.[0] + (.[1]|{shoreMetres,roadMetres})' "$OSEA_CONFIG/europe.json" config/europe.json > "$root/bands"
mv "$root/bands" "$OSEA_CONFIG/europe.json"
pbf coastal_context a
jq '.jobs["0"].inputs=["a"] | .jobs["0"].cells[][1]=["a"]' "$plan" > "$root/context"
"$exe" route "$root/context" a "$root/a.osm.pbf" "$root"
"$exe" build "$root/context" 0 "$root" "$root" "$root/coastal" 2
dump "$root/coastal"
rows 'INDEX(.[];.id) as $m |
    ($m["w1/Building"]|not) and ($m["w2/Building"]|not) and
    $m["w3/Road"].attributes.categoryOfRoad==2 and ($m["w4/Road"]|not) and
    ([$m["w3/Road"].paths[0][2,4]]|sort|.[0]>1231700 and .[0]<1232100 and .[1]>1267900 and .[1]<1268300) and
    ([.[]|select(.id=="w5/Road")]|length==2 and (map(select(.owner))|length)==1) and
    ($m["w8/Road"]|not) and $m["w5/Road"].source=={"ref":"A5","highway":"residential"} and
    $m["w6/Runway"] and ($m["w7/RestrictedArea"].edges|length)>0 and
    $m["w7/RestrictedArea"].attributes.restriction==[null] and
    $m["n11/LandElevation"].attributes.elevation==353.6 and ($m["n12/LandElevation"]|not) and
    $m["n28/LandElevation"].attributes.elevation== -2.1 and
    $m["n13/LandRegion"].attributes.featureName[0].name=="Platja" and
    $m["n13/LandRegion"].attributes.natureOfSurface==[4] and ($m["n13/SeabedArea"]|not) and
    $m["n14/LandRegion"].attributes.categoryOfLandRegion==[18] and ($m["n15/LandRegion"]|not) and
    $m["n16/Landmark"].attributes.function==[20] and ($m["n29/Landmark"]|not) and
    $m["n17/FortifiedStructure"].attributes.categoryOfFortifiedStructure==1 and
    $m["n18/FortifiedStructure"].attributes.categoryOfFortifiedStructure==2 and
    $m["n19/AirportAirfield"] and $m["n20/AnchorageArea"].attributes.categoryOfAnchorage==[7] and
    ([$m["n20/SeabedArea"].attributes.surfaceCharacteristics[].natureOfSurface]==[1,4]) and
    $m["n21/MooringArea"] and ($m["n22/AnchorageArea"]|not) and
    $m["n22/RestrictedArea"].attributes.restriction==[1] and $m["n23/RestrictedArea"].attributes.restriction==[null] and
    $m["n24/SeaAreaNamedWaterArea"].attributes.featureName[0].name=="Estany" and
    $m["n25/LandArea"].owner and $m["n25/LandArea"].attributes.featureName[0].name=="Peñón" and
    $m["n26/IslandGroup"].attributes.scaleMinimum>1000000 and $m["n27/RestrictedArea"].attributes.restriction==[1]'

# Workers require a verified grouped plan. Never synthesize a missing one.
(
    mkdir "$root/worker"
    ln -s "$PWD/tools" "$root/worker/tools"
    ln -s "$exe" "$root/worker/osea-translate"
    cd "$root/worker" || exit
    export MEMBERS='["west","east"]'
    reject bash tools/worker.sh
    [[ ! -e regions.json ]]
)

# A sub-grid spit collapses to a line after subtracting the lake. Both
# remaining pieces and the separate island must survive the following union.
setup '[0,0,0.25,0.25]' .1 .1 .100004 .100004 spit
window spit spit
rows 'any(.[]; .id=="0_0/LandArea" and ([.paths[]|select(.[0]==2)]|length)==3)
      and any(.[]; .id=="0_0/UnsurveyedArea" and (.paths|length)>=2)'

# A waterway can combine a polygon and a channel crossing the tile edge.
# Only the polygon cuts a hole in land. The chart feature retains both.
setup '[0,0,0.25,0.25]' -1 -1 1 1
window mixed_river mixed_river
rows 'any(.[]; .id=="0_0/LandArea" and [.paths[][0]]==[2,3])
      and any(.[]; .id=="0_0/UnsurveyedArea" and [.paths[][0]]==[2])
      and any(.[]; .id=="r21/River" and ([.paths[][0]]|sort)==[1,2])'

window boat_filter boat_filter
rows '([.[]|select(.type=="River" or .type=="Canal")|.id]|sort)==
      ["w1/River","w11/Canal","w13/River","w15/Canal","w2/River","w3/River","w4/Canal","w8/River","w9/River"] and
      any(.[];.id=="w2/River" and .attributes.scaleMinimum==15000) and
      any(.[];.id=="w8/River" and .attributes.scaleMinimum==700000) and
      all(.[];(.id|startswith("w10/")|not)) and any(.[];.type=="UnsurveyedArea")'

# Channel networks that reach neither the sea nor a large water, and end
# inside every window that holds them, are dropped. A small lake joins the
# canals that touch it.
setup '[0,0,0.5,0.25]' -1 -1 1 0.125
window isolated isolated_channels
rows '([.[]|select(.type=="Canal")|.id]|unique)==
      ["w10/Canal","w2/Canal","w3/Canal","w4/Canal","w5/Canal","w7/Canal"] and
      any(.[];.id=="w6/Lake")'
expect '.rejections["isolated-waterway"]==4 and .isolatedWaterways==4' "$out/test.report.json"

# Remove two isolated inland waters and their road context before composition.
setup '[0,0,0.25,0.25]' -1 -1 1 1
window far_lakes inland_lakes
expect '.isolatedLakeCandidates==2 and .isolatedLakesRemoved==2' "$out/test.report.json"
rows 'INDEX(.[];.id) as $m |
    ($m["w3/Lake"]|not) and ($m["w4/Lake"]|not) and
    ([$m["0_0/LandArea"].paths[]|select(.[0]==3)]|length)==10 and
    ($m["0_0/UnsurveyedArea"].paths|length)==10'

# Near open water the 2.8 ha lake disappears and the 11 ha lake stays.
setup '[0,0,0.25,0.25]' -1 0.055 1 1
window inland_lakes inland_lakes
rows 'INDEX(.[];.id) as $m |
    ($m["w1/Lake"]|not) and ($m["w2/osea:Water"]|not) and ($m["w12/Road"]|not) and
    ($m["w3/Lake"]|not) and
    $m["w4/Lake"].attributes.scaleMinimum==65000 and
    $m["w5/Lake"].attributes.scaleMinimum==200000 and
    $m["w6/Lake"] and $m["w7/osea:Water"] and $m["w8/Lake"] and
    $m["w9/SeaAreaNamedWaterArea"] and $m["w10/Lake"] and
    $m["w113/Pontoon"] and $m["w114/Rapids"] and $m["w115/Bridge"] and
    $m["w116/CableOverhead"] and
    ([$m["0_0/LandArea"].paths[]|select(.[0]==3)]|length)==11'

# One Full basemap hole and 19 untyped OSM ponds rank as 20 basins.
# The smallest OSM pond is the only shoreline near a house and road.
setup '[0,0,0.25,0.25]' -1 -1 1 1 pond
fixture="$root/fixtures"
mkdir "$fixture"
awk 'BEGIN {
    print "<osm version=\"0.6\">"
    for (i=1;i<=20;i++) {
        x=i==20 ? 0.0101 : i/100
        y=i==20 ? 0.0997 : 0.1
        d=i==20 ? 0.0001 : 0.003+i*0.0001
        for (j=0;j<4;j++)
            printf "<node id=\"%d\" version=\"1\" lon=\"%.5f\" lat=\"%.5f\"/>\n", i*10+j,x+d*(j==1||j==2),y+d*(j>=2)
    }
    for (i=1;i<=21;i++) {
        printf "<way id=\"%d\" version=\"1\">",i
        for (j=0;j<(i==21 ? 2 : 5);j++)
            printf "<nd ref=\"%d\"/>",(i==21 ? 20 : i)*10+j%4
        if (i==21) print "<tag k=\"highway\" v=\"primary\"/>"
        else if (i==20) print "<tag k=\"building\" v=\"yes\"/>"
        else print "<tag k=\"natural\" v=\"water\"/>"
        print "</way>"
    }
    print "</osm>"
}' > "$fixture/ponds.osm"
window ponds ponds
expect '.isolatedLakeCandidates==20 and .isolatedLakesRemoved==13 and
    .rejections["isolated-lake"]==12' "$out/test.report.json"
rows 'INDEX(.[];.id) as $m |
    ($m["w12/osea:Water"]|not) and $m["w13/osea:Water"] and
    ($m["w20/Building"]|not) and ($m["w21/Road"]|not) and
    ([$m["0_0/LandArea"].paths[]|select(.[0]==3)]|length)==7 and
    ($m["0_0/UnsurveyedArea"].paths|length)==7'

setup '[0,0,0.25,0.25]' -1 0.095 1 1 pond
window coastal_ponds ponds
rows 'INDEX(.[];.id) as $m |
    $m["w1/osea:Water"] and $m["w20/Building"] and $m["w21/Road"]'
# Eighteen untyped ponds, one wastewater pond and the Full basemap hole fall below 10 ha.
sed -i 's/lat="0.10[34][0-9]0"/lat="0.10100"/g' "$fixture/ponds.osm"
sed -i 's|<way id="1">|&<tag k="water" v="wastewater"/>|' "$fixture/ponds.osm"
window small_ponds ponds
expect '.isolatedLakeCandidates==20 and .isolatedLakesRemoved==20' "$out/test.report.json"
rows 'all(.[]; .type!="osea:Water" and .type!="Building" and .type!="Road")'
# The country plans must match their stored grids too.
mkdir "$root/pacific"
ln -s "$PWD"/{config,tools} "$root/pacific/"
for country in japan australia; do
    (cd "$root/pacific"; GITHUB_OUTPUT=$root/$country.out bash tools/pacific.sh "$country" plan)
    [[ $(sed -n 's/^workers=//p' "$root/$country.out" | jq length) == 6 ]]
done
