#!/usr/bin/env bash
source tests/common.sh
plan=$root/plan.json
regional=$root/regions.json
"$exe" plan "$plan" "$regional"
"$exe" regions "$plan" "$root/checked.json"
cmp "$regional" "$root/checked.json"
jq --slurpfile coast config/coast-grid-v1.json -cS -f tools/regions.jq "$plan" > "$root/old"
cmp "$regional" "$root/old"
expect '(.jobs|length)==518 and (.sources|length)==133 and
  ([.jobs[].cells[][0]] as $owners | ($owners|unique|length)==10478 and ($owners|length)==10478 and
  all([[30.36,59.93],[31.6,60.75],[28.18,59.3],[35.4,61.7],[37.62,55.75],[49.1,55.79],
       [19.05,47.50],[6.96,50.94],[-9.14,38.7],[24.96,60.15],[1.31,51.12],[12.34,45.43],
       [30.74,46.48]][];map(.*4|floor) as $key|$owners|index([$key])))' "$regional"
jq '.sources.malta="https://example.com/invalid-261101.osm.pbf"' "$plan" > "$root/wrong"
reject "$exe" regions "$root/wrong" "$root/checked.json"
cmp "$regional" "$root/checked.json"
jq '.sources|with_entries(.key="pbf-"+.key|.value={})' "$plan" > "$root/all"
echo '{}' > "$root/none"
"$exe" ready "$regional" "$root/all" "$root/none" 518 > "$root/groups"
expect 'length<260 and ([.[].members[]]|unique|length)==518 and ([.[].cells]|add)==10478 and
    all(.[];.cells<=72 and (.members|length)<=8)' "$root/groups"
echo '{"pbf-malta":{"recovered":true,"id":42,"digest":"x"}}' > "$root/one"
"$exe" ready "$regional" "$root/one" "$root/none" 32 > "$root/groups"
expect 'length==1 and .[0].pattern=="" and (.[0].recovered|fromjson|.[0].id)==42' "$root/groups"
setup '[0,0,0.5,0.25]' -1 -1 1 0.125
cat > "$plan" <<'EOF'
{"policy":{"contextDegrees":0.06},"sources":{"a":"old","b":"new"},"jobs":{"0":{"inputs":["a","b"],"cells":[[[0,0],["a","b"]],[[1,0],["a","b"]]]}}}
EOF
pbf original a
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
