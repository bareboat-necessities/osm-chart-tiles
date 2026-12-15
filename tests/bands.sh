#!/usr/bin/env bash
source tests/common.sh
charts=$5
setup '[4.01,52.01,4.49,52.24]' 3 51 4.2 53
window harbour harbour capital
"$exe" pack "$out" "$root/work" test
"$exe" bands "$root/work" "$root" "$root/result"
index=$root/result/catalog.json
"$charts" "$index" --verify
"$charts" "$index" --features-only --scale 30000000 --dump |
    jq -se 'length==1 and .[0].source.name=="Capital"' >/dev/null
reject "$charts" "$root/work/catalog.json" --catalog-only
expect '.sourceCellCount==2 and (.sourceRegions|length)==2 and
  all(.sourceRegions[]; .=="test") and (.sources.test.inputs|length)>0' "$index"
expect '.format==2 and [.bands[].name]==["Overview","General","Coastal","Approach","Harbor","Berthing"] and
  ([.assets[].band]|unique)==[1,2,3,4,5,6] and
  ([.tiles[]|select(.id|startswith("b1_"))]|length)==40 and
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
for bad in '.bands[1].above=5' '.tiles[0].id="b6_0_0.osea"' '.tiles[0].offset=1' '.assets[].url="other"'; do
    jq "$bad" "$index" > "$root/bad.json"
    reject "$charts" "$root/bad.json" --catalog-only
done
