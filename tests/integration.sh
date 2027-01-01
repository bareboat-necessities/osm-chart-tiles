#!/usr/bin/env bash
# Copyright (c) 2026 Mikhail Grushinskiy
source tests/common.sh
setup '[4.01,52.01,4.49,52.24]' 3 51 4.2 53
window harbour harbour harbour
expect '.rejectedDuringIngestion["missing-node"]==1' "$out/test.report.json"
rows 'INDEX(.[];.id) as $m |
 ($m["w14/Building"].source|has("addr:street")|not) and $m["w15/Building"]==null and
 $m["w13/SmallCraftFacility"] and $m["w19/Bridge"] and ($m["w19/SpanFixed"]|not) and $m["w20/SpanFixed"] and
 $m["w10/HarbourFacility"].attributes.categoryOfHarbourFacility==[5] and
 all(["n1","n4"][]; $m[.+"/SmallCraftFacility"].attributes.categoryOfSmallCraftFacility==[13]) and
 $m["n1/SmallCraftFacility"].source.seasonal=="summer" and $m["n1/ShorelineConstruction"] and
 ([.[]|select((.id|startswith("n1/")) and .owner)]|length)==1 and
 ($m["n1/SmallCraftFacility"].links|any(.[];.==["AdditionalInformation","n1/ContactDetails"])) and
 $m["n3/osea:Nautical"].source.depth=="0" and $m["w16/RestrictedArea"].attributes.restriction==[null] and
 ($m["n2/LateralBuoy"] as $a | $m["n2/LightSectored/sectors"] as $b |
 ($a.links|any(.[];.==["StructureEquipment",$b.id])) and $a.attributes.scaleMinimum==$b.attributes.scaleMinimum and
 ($b.attributes.sectorCharacteristics|length)==2 and $a.attributes.topmark.topmarkDaymarkShape==5)'
rows '[.[]|select(.id=="r11/RestrictedArea")] as $zones |
 ($zones|length)==2 and ($zones|map(select(.owner))|length)==1 and
 $zones[0].attributes==$zones[1].attributes and $zones[0].attributes.restriction==[1] and
 any($zones[].paths[];.[0]==3) and
 all($zones[].edges[];. as $p|any(range(1;length;2);$p[.]!=42500000)) and
 ([$zones[]|[.paths[]|. as $p|range(1;length;2)|select($p[.]==42500000)|$p[.+1]]|unique]|unique|length)==1'
for path in "$out"/*.osea; do
    "$limits" "$path"
    "$reader" "$path" --dump | jq -s 'map(.id)' > "$root/prior"
    for scale in 6000 25000 150000 500000 3000000; do
        "$reader" "$path" --dump --scale "$scale" | jq -s 'map(.id)' > "$root/visible"
        jq -e --slurpfile old "$root/prior" '(. - $old[0])==[] and any(.[];endswith("/UnsurveyedArea"))' "$root/visible" >/dev/null
        mv "$root/visible" "$root/prior"
    done
    head -c -1 "$path" > "$root/truncated.osea"
    reject "$reader" "$root/truncated.osea" --verify
    cp "$path" "$root/bad.osea"
    printf 'OOPS' | dd of="$root/bad.osea" bs=1 seek=55 conv=notrunc status=none
    reject "$reader" "$root/bad.osea" --verify
done
"$exe" pack "$out" "$root/product"
"$exe" audit "$root/product" > "$root/audit"
expect '.counts.partitions==10' "$root/audit"
cat=$root/product/catalog.json
"$reader" "$cat" --dump --id n2/LightSectored/sectors | jq -se 'length==1 and .[0].attributes.sectorCharacteristics!=null'
"$reader" "$cat" --extract "$root/extract"
for p in "$out"/*.osea; do cmp "$p" "$root/extract/${p##*/}"; done
reject "$reader" "$cat" --extract "$root/extract"
reject "$reader" "$cat" --level 5
reject "$reader" "$cat" --repeat 0
reject "$reader" "$cat" --scale -1
reject "$reader" "$cat" --features-only --surfaces-only
"$exe" preview "$cat" "$root/product/preview.png"
bash tools/measure.sh "$out" "$root/product" > "$root/product/measurements.json"
expect '(.levels|length)==3 and (.queries|length)==5' "$root/product/measurements.json"
"$exe" seal "$root/product" preview.png measurements.json
"$exe" audit "$root/product"
report=$(echo "$root/product"/*.preservation.json)
"$exe" compare "$report" "$report" | jq -e '.regions=={}'
jq '.test.candidates+=1' "$report" > "$root/bad"
reject "$exe" compare "$report" "$root/bad"
jq '.test.mappedSource.bad=1' "$report" > "$root/bad"
reject "$exe" compare "$report" "$root/bad"
