#!/usr/bin/env bash
# Copyright (c) 2026 Mikhail Grushinskiy
source tests/common.sh
"$exe" classify <<'EOF' | jq -se '
  .[0]==["osea:Mooring"] and .[1]==["MooringBuoy"] and .[2]==["Dolphin"] and
  .[3]==["Pile"] and .[4]==["Bollard"] and .[5]==["HarbourFacility"] and
  (.[6]|index("SmallCraftFacility")|not) and .[7]==["SmallCraftFacility"] and
  (.[8]|index("Daymark")|not) and (.[9]|index("Daymark")) and
  (.[10]|index("osea:Nautical")) and (.[11]|index("Wreck")) and
  (.[12]|index("CableSubmarine")) and (.[13]|index("RescueStation")) and
  (.[14]|index("SmallCraftFacility")) and (.[15]|index("osea:IntertidalArea")) and
  (.[16]|index("Landmark")) and (.[17]|index("LandRegion")) and (.[18]|index("LateralBuoy")) and
  .[19]==["CardinalBeacon"] and .[20]==["IsolatedDangerBuoy"] and (.[21]|index("Landmark")) and
  (.[22]|index("Landmark")) and (.[22]|index("SpecialPurposeGeneralBeacon")|not) and
  (.[23]|index("Landmark")|not) and (.[24]|index("Landmark")|not)'
{"seamark:type":"mooring"}
{"seamark:type":"mooring","seamark:mooring:category":"buoy"}
{"seamark:type":"mooring","seamark:mooring:category":"deviation_dolphin"}
{"seamark:type":"mooring","seamark:mooring:category":"pile"}
{"seamark:type":"mooring","seamark:mooring:category":"bollard"}
{"amenity":"ferry_terminal","ferry":"yes"}
{"amenity":"fuel","fuel:diesel":"yes"}
{"amenity":"fuel","boat":"yes"}
{"seamark:type":"buoy_lateral","seamark:topmark:shape":"cylinder"}
{"seamark:type":"daymark"}
{"seamark:type":"future-class","building":"yes"}
{"historic":"wreck"}
{"location":"underwater","power":"cable"}
{"emergency":"marine_rescue"}
{"shop":"chandlery"}
{"natural":"wetland","wetland":"tidalflat"}
{"man_made":"tower"}
{"natural":"cape"}
{"seamark:buoy_lateral:category":"port"}
{"seamark:type":"beacon_special_purpose","seamark:beacon_special_purpose:category":"north"}
{"seamark:type":"buoy_cardinal","seamark:buoy_cardinal:colour":"black;red;black"}
{"building":"lighthouse","name":"Plain Lighthouse"}
{"man_made":"lighthouse","seamark:type":"light_major","seamark:beacon_special_purpose:shape":"tower","seamark:light:colour":"white"}
{"historic":"monument","memorial":"plaque","name":"Plaque"}
{"historic":"memorial","memorial:type":"plaque","name":"Plaque"}
EOF
setup '[0,0,0.5,0.25]' -1 -1 1 0.125
window seam building_seam
rows '[.[]|select(.type=="Building")]|length==2 and
    all(.[];.id=="w1/Building" and .source=={"building":"yes","office":"government","admin_level":"2"})'
for order in 'old new' 'new old'; do
    window revisions $order
    rows '[.[]|select(.origin!=null and .origin!=[])]|length==1 and .[0].id=="w5/Fairway" and .[0].paths[0][1:3]==[1100000,1600000]'
done
window services services
rows 'INDEX(.[];.id) as $m | def a($id): $m[$id].attributes;
  a("n101/DistanceMark").measuredDistanceValue=={waterwayDistance:12.5,distanceUnitOfMeasurement:3} and
  a("n121/DistanceMark").measuredDistanceValue=={waterwayDistance:3,distanceUnitOfMeasurement:5} and
  a("n122/DistanceMark").measuredDistanceValue=={waterwayDistance:4,distanceUnitOfMeasurement:4} and
  a("n102/DistanceMark").measuredDistanceValue=={waterwayDistance:7,distanceUnitOfMeasurement:4} and
  a("n103/osea:NoticeMark")["osea:notice"]==[{"osea:noticeCategory":"no_anchoring","osea:noticeFunction":"prohibition",
    "osea:noticeSystem":"cevni","osea:noticeImpact":["upstream","downstream"]}] and
  ([a("n104/osea:NoticeMark")["osea:notice"][]|.["osea:noticeCategory"]]==["no_berthing","speed_limit"]) and
  a("n105/osea:TurningBasin")["osea:maximumLength"]==60 and
  a("n106/SignalStationWarning").categoryOfSignalStationWarning==[15] and
  a("n106/osea:LiveData").onlineResource==[{linkage:"https://example.org/gauge",headline:"water_level"}] and
  a("n107/osea:LiveData")["osea:liveData"]==["webcam"] and
  a("n108/osea:SafetyEquipment")["osea:safetyEquipment"]=="life_ring" and
  $m["n109/osea:SafetyEquipment"] and ([.[]|select(.id|test("^n11[02]/"))]==[]) and
  a("n113/osea:CrewService")["osea:service"]=="hospital" and $m["n124/osea:CrewService"] and
  $m["n114/osea:BoatCampsite"] and ($m["n114/osea:Nautical"]|not) and $m["n115/osea:DiveSite"] and
  $m["n116/osea:PaddleAccess"] and ($m["n116/osea:Whitewater"]|not) and
  a("n117/Obstruction").categoryOfObstruction==20 and a("n117/Obstruction").waterLevelEffect==3 and
  a("n118/Obstruction").categoryOfObstruction==2 and
  (a("n119/MooringBuoy")|.visitorsMooring and .maximumPermittedVesselLength==12 and .["osea:maximumStay"]=="3 days") and
  a("n120/RescueStation").categoryOfRescueStation==[1]'
rows 'INDEX(.[];.id) as $m | def a($id): $m[$id].attributes;
  (a("w201/River")|.["osea:maximumDraught"]==2.4 and .["osea:vesselSpeedLimit"]=={speedLimit:12,speedUnits:2}) and
  a("w202/SmallCraftFacility").categoryOfSmallCraftFacility==[14,16,17,18] and
  (a("w202/HarbourFacility")["osea:information"] | .["w202/ContactDetails"].attributes.communicationChannel==["9","16"] and
    (.["w202/ServiceHours"].attributes | .periodicDateRange==[{dateStart:"----04--",dateEnd:"----09--"}] and
      .scheduleByDayOfWeek[0].timeIntervalsByDayOfWeek[0]=={dayOfWeek:[2,1],dayOfWeekIsRange:true,timeOfDayStart:["080000"],timeOfDayEnd:["200000"]}) and
    .["w202/ServiceHours/2"].attributes.scheduleByDayOfWeek[0].timeIntervalsByDayOfWeek[0].timeOfDayStart==["090000","130000"]) and
  a("w203/osea:CrewService")["osea:service"]=="groceries" and $m["w203/Building"] and
  a("w212/Building").scaleMinimum>a("w212/osea:CrewService").scaleMinimum and
  a("w212/osea:CrewService").scaleMinimum==a("w203/osea:CrewService").scaleMinimum and
  a("w204/osea:WaterSportsArea")["osea:waterSport"]==["water_ski"] and $m["w205/osea:IceRoad"] and
  (a("w206/ShorelineConstruction")|.["osea:mooringPermission"]=="guest" and .["osea:maximumStay"]=="24 hours" and .["osea:maximumDraught"]==1.8) and
  a("w206/SmallCraftFacility").categoryOfSmallCraftFacility==[1,12] and ($m["w206/osea:Mooring"]|not) and
  (a("w207/RestrictedArea")|.restriction==[27] and .vesselSpeedLimit==[{speedLimit:5,speedUnits:4}] and (has("periodicDateRange")|not)) and
  a("w207/RestrictedArea/closure1")==(a("w207/RestrictedArea/closure1")|{featureName,scaleMinimum}+
    {restriction:[7],periodicDateRange:[{dateStart:"----0401",dateEnd:"----0731"}]}) and
  a("w208/HighConfidenceDepthArea").depthRangeMinimumValue==11.5 and
  (a("w209/Berth")|.minimumBerthDepth==4.5 and .maximumPermittedDraught==4 and .categoryOfCargo==[2,5]) and
  (a("w210/LockBasin")|.horizontalClearanceFixed.horizontalClearanceValue==9.5 and .horizontalLength==90 and .["osea:maximumHeight"]==6 and
    .["osea:information"]["w210/ServiceHours"].attributes.information==[{language:"und",text:"sunrise-sunset"}]) and
  $m["w211/osea:Portage"]'
window cities geographic_names
rows '[.[]|select(.type=="LandRegion")]|length==8 and
  all(.[];.attributes.scaleMinimum>500000 and .attributes.featureName[0].nameUsage==1 and
  ([.source|to_entries[]|select(.key|startswith("name"))|.value]|unique)==([.attributes.featureName[].name]|unique)) and
  any(.[];.source.name=="Ладожское озеро" and .attributes.featureName[0].language=="rus")'
window approach approach_across_boundary
rows 'INDEX(.[];.id) as $m | $m["n2/CardinalBuoy"].attributes.scaleMinimum>=45000 and
    $m["n1/LateralBuoy"].attributes.scaleMinimum>$m["n2/CardinalBuoy"].attributes.scaleMinimum and
    ([.[]|select(.id|startswith("n1/"))|.attributes.scaleMinimum]|unique|length)==1 and
    all(.[]|select(.type=="ShorelineConstruction");.attributes.scaleMinimum<22000)'
window shoreline waterfront_and_restrictions
rows 'INDEX(.[];.id) as $m | $m["w1/osea:Nautical"] and ($m["w2/Building"]|not) and
    ([3,4,5]|map($m["w\(.)/Building"].attributes.scaleMinimum))==[7999,29999,59999] and
    $m["w6/RestrictedArea"].attributes.restriction==[3,7,27] and
    $m["w6/RestrictedArea"].attributes.categoryOfRestrictedArea==[4] and
    any(.[];.type=="Bridge" and .attributes.openingBridge==false) and all(.[];.type!="SpanFixed")'
window venice venice_canals
rows '[.[]|select(.id=="w2/LandArea")]|length==2 and (map(select(.owner))|length)==1 and .[0].attributes.scaleMinimum>100000'
# Even/odd ray crossings over the decoded polygon rings, including holes.
rows 'def inside($x;$y): ([.[]|select(.type=="LandArea" and (.id|contains("_")))|.paths[] as $p|
    range(3;($p|length);2) as $i| $p[$i-2] as $a | $p[$i-1] as $b | $p[$i] as $c | $p[$i+1] as $d |
    select((($b>$y)!=($d>$y)) and ($x<($c - $a)*($y - $b)/($d - $b)+$a))]|length%2==1);
    inside(1500000;1100000) and inside(700000;600000) and (inside(2500000;1100000)|not) and (inside(400000;750000)|not)'
window nested nested_water
rows '[.[]|select(.id|startswith("r10/"))]|length==1 and ([.[0].paths[][0]]==[2,3,2,3])'
setup '[0,0,0.5,0.25]' -1 -1 1 1
window wet inside_water
rows '([.[]|select(.id|startswith("n"))|.id|split("/")[0]]|unique|length)==13 and
    any(.[];.type=="UnderwaterAwashRock" and .attributes.valueOfSounding==0 and .attributes.waterLevelEffect==3) and
    all(.[]|select(.source["seamark:rock:depth"]=="6 ft");.attributes.valueOfSounding==null) and
    ([.[]|select(.type=="osea:FuelLocation")]|length)==1 and ([.[]|select(.type=="SmallCraftFacility")]|length)==1 and
    all(.[]|select(.type=="UnsurveyedArea");.attributes["osea:reducePattern"]==false)'
expect '.unknown["seamark:light:colour=purple"]>=1' "$out/test.report.json"
window bridges disconnected_channel_crossings
rows '[.[]|select(.type=="Bridge")|.id]|sort==["w3/Bridge","w5/Bridge"]'
window cables water_crossings
rows '([.[]|select(.type=="osea:CableCrossing")]|length)==3 and
    ([.[]|select(.type=="osea:CableCrossing" and .source.power)]|length==2 and
    (map(.id)|unique|length)==1 and all(.[];.source.layer=="-1" and .source.name=="Валаам - Ляскеля")) and
    any(.[];.type=="osea:Ford") and all(.[];.type!="CableOverhead") and
    ([.[]|select(.type=="CableSubmarine")]|length==2 and
      all(.[];.id=="w5/CableSubmarine" and .paths[0][0]==1)) and
    ([.[]|select(.id|startswith("n13/"))]|length==1 and
      .[0].type=="osea:SubmarineCablePoint" and .[0].paths==[[0,1200000,1100000]] and
      .[0].attributes.featureName[0].name=="Ladoga" and .[0].source["seamark:type"]=="cable_submarine")'
# The production region B boxes keep known ports on the right side.
expect '. as $c | def b: . as $p | any($c.aids.regionB[];
      $p[0]>=.[0] and $p[0]<.[2] and $p[1]>=.[1] and $p[1]<.[3]);
    all([139.65,35.45],[127.68,26.21],[142.19,27.09],[129.3,34.2],[141.68,45.42],
        [145.58,43.33],[129.04,35.1],[124.68,37.97],[128.6,38.2],[120.95,14.58],
        [125.6,7.07],[-80.13,25.77],[-157.87,21.3],[-43.17,-22.9],[-52.7,47.56],
        [-68.5,63.75],[-165.4,64.5],[-170.7,-14.27],[144.75,13.45];b) and
    all([-25.67,37.74],[-25.06,17.02],[-21.9,64.15],[-51.7,64.18],[-68.75,76.53],
        [-173.23,64.42],[-149.57,-17.53],[-171.76,-13.83],[-175.2,-21.13],
        [131.9,43.1],[122.7,37.4],[121.5,31.2],[125.4,38.73],[127.6,39.83],
        [120.27,22.6],[126.59,5.56],[125.48,4.73];b|not)' "$OSEA_CONFIG/translation.json"
# Region B covers the eastern tile in this policy only.
setup '[0,0,0.5,0.25]' -1 -1 1 0.125
jq '.aids.regionB=[[0.25,0,0.5,0.25]]' "$OSEA_CONFIG/translation.json" > "$root/translation.json"
cp "$OSEA_CONFIG/translation.json" "$root/translation.saved"
mv "$root/translation.json" "$OSEA_CONFIG/translation.json"
window aids aids
rows 'INDEX(.[];.id) as $m | def a($id): $m[$id].attributes;
    a("n1/LateralBuoy") as $b | $b.categoryOfLateralMark==1 and $b.colour==[3] and $b.buoyShape==4 and
    $b["osea:inferred"]==["structure","categoryOfLateralMark","colour","buoyShape"] and $m["n1/LateralBuoy"].owner and
    ($m["n1/LateralBuoy"].links|any(.[];.==["StructureEquipment","n1/LightAllAround/0"])) and
    (a("n7/LateralBuoy")|.colour==[4] and .buoyShape==4 and .["osea:inferred"]==["colour","buoyShape"]) and
    ([.[]|select(.type=="LateralBuoy")|.id|split("/")[0]]|sort)==
      ["n1","n10","n19","n23","n25","n27","n35","n44","n5","n57","n59","n7","n82","n9"] and
    $m["n2/LightAllAround/0"] and $m["n3/LightSectored/sectors"] and $m["n4/LightAllAround/0"] and
    $m["n18/LightAllAround/0"] and $m["n22/LightAllAround/0"] and $m["n28/LightAllAround/0"] and
    $m["n26/LightAllAround/1"] and $m["n26/LightAllAround/2"] and
    (a("n25/LateralBuoy")|.categoryOfLateralMark==1 and .colour==[3] and .buoyShape==2 and
      .["osea:inferred"]==null) and
    (a("n27/LateralBuoy")|.categoryOfLateralMark==3 and .colour==[3,4,3]) and
    (a("n5/LateralBuoy")|.categoryOfLateralMark==2 and .colour==[3] and .buoyShape==1) and
    (a("n9/LateralBuoy")|.categoryOfLateralMark==4 and .colour==[3,4,3]) and
    (a("n23/LateralBuoy")|.categoryOfLateralMark==1 and .colour==[4]) and
    (a("n10/LateralBuoy")|.categoryOfLateralMark==2 and .colour==[3] and .["osea:inferred"]==["buoyShape"]) and
    (a("n6/IsolatedDangerBeacon")|.colour==[2,3,2] and .beaconShape==5 and ."osea:incomplete"==null) and
    (a("n59/LateralBuoy")|.categoryOfLateralMark==2 and .colour==[4] and .buoyShape==1 and
      .["osea:inferred"]==["categoryOfLateralMark","buoyShape"]) and
    (a("n58/LateralBeacon")|.categoryOfLateralMark==2 and .colour==[4] and .beaconShape==5 and
      .["osea:inferred"]==["beaconShape"] and .topmark.topmarkDaymarkShape==1) and
    (a("n55/CardinalBeacon")|.categoryOfCardinalMark==2 and .colour==[2,6,2] and .beaconShape==5 and
      .["osea:inferred"]==["class","beaconShape"]) and ($m["n55/SpecialPurposeGeneralBeacon"]|not) and
    (a("n56/IsolatedDangerBuoy")|.colour==[2,3,2] and .buoyShape==4 and
      .topmark=={"colour":[2],"topmarkDaymarkShape":4} and
      .["osea:inferred"]==["class","buoyShape","topmark"]) and ($m["n56/CardinalBuoy"]|not) and
    (a("n80/CardinalBeacon")|.categoryOfCardinalMark==1 and .colour==[2,6] and .beaconShape==5 and
      .topmark=={"colour":[2],"topmarkDaymarkShape":13} and
      .["osea:inferred"]==["colour","beaconShape","topmark"]) and
    (a("n80/LightAllAround/0")|.colour==[1] and .["osea:inferred"]==["colour"]) and
    (a("n81/CardinalBuoy")|.categoryOfCardinalMark==2 and .colour==[2,6,2] and
      .topmark.topmarkDaymarkShape==11 and .["osea:inferred"]==["categoryOfCardinalMark","buoyShape"]) and
    (a("n81/LightAllAround/0")|.colour==[1] and .["osea:inferred"]==null) and
    (a("n82/LateralBuoy")|.categoryOfLateralMark==1 and .colour==[3] and
      .["osea:inferred"]==["categoryOfLateralMark","colour","buoyShape"]) and
    (a("n83/LateralBeacon")|.categoryOfLateralMark==1 and .colour==[3] and .beaconShape==1 and
      .["osea:inferred"]==["colour"]) and
    (a("n83/LightAllAround/0")|.colour==[3] and .["osea:inferred"]==["colour"]) and
    (a("n84/SafeWaterBuoy")|.colour==[3,1] and .topmark=={"colour":[3],"topmarkDaymarkShape":3}) and
    (a("n57/LateralBuoy")|.categoryOfLateralMark==2 and .colour==[4] and .buoyShape==1 and
      .["osea:inferred"]==["class","buoyShape"]) and
    (a("n50/Landmark")|.categoryOfLandmark==[17] and .function==[33] and .colour==[1,3]) and
    ($m["n50/SpecialPurposeGeneralBeacon"]|not) and $m["n50/LightAllAround/0"] and
    (a("n51/Landmark")|.categoryOfLandmark==[17] and .function==[33] and .colour==[1] and
      .["osea:inferred"]==["structure"]) and ($m["n51/SpecialPurposeGeneralBeacon"]|not) and
    ($m["w102/Landmark"].paths|length==1 and .[0][0]==0 and length==1) and
    $m["w102/LightAllAround/0"].paths[0][0]==0 and
    (a("w103/Landmark")|.categoryOfLandmark==[17] and .function==[33]) and
    $m["w103/Landmark"].paths[0][0]==0 and ($m["w103/Building"]|not) and
    $m["w104/Landmark"].paths[0][0]==0 and ($m["n52/Landmark"]|not) and
    a("w104/Landmark").scaleMinimum==a("n52/LightAllAround/0").scaleMinimum and
    (a("n85/Landmark")|.function==[33] and .scaleMinimum!=a("w104/Landmark").scaleMinimum) and
    ($m["n53/Landmark"]|not) and ($m["n54/Landmark"]|not) and
    (a("n8/CardinalBuoy")|.categoryOfCardinalMark==3 and .colour==[6,2] and .buoyShape==4) and
    a("n8/RadarTransponderBeacon").categoryOfRadarTransponderBeacon==2 and
    $m["n8/LightAllAround/0"].attributes.rhythmOfLight.lightCharacteristic==25 and
    a("n11/Landmark").categoryOfLandmark==[3] and
    (a("n12/Landmark")|.categoryOfLandmark==[17] and .function==[29]) and
    (a("n13/Landmark")|.categoryOfLandmark==[17] and .function==[33]) and
    ($m["n13/Landmark"].links|any(.[];.==["StructureEquipment","n13/LightAllAround/0"])) and
    a("n14/Landmark").categoryOfLandmark==[9] and a("n15/Landmark").categoryOfLandmark==[13] and
    a("n16/Landmark").categoryOfLandmark==[7] and
    (a("n21/Landmark")|.categoryOfLandmark==[25] and .visualProminence==1) and
    (a("n24/Landmark")|.categoryOfLandmark==[20] and .function==[20]) and
    (a("n29/Landmark")|.categoryOfLandmark==[17] and .function==[33] and .["osea:inferred"]==["structure"]) and
    ($m["n29/Landmark"].links|any(.[];.==["StructureEquipment","n29/LightAllAround/0"])) and
    $m["n31/Landmark"] and ($m["n30/Landmark"]|not) and $m["n30/LightAllAround/0"] and
    $m["n32/Landmark"] and ($m["n32/LateralBuoy"]|not) and ($m["n35/Landmark"]|not) and
    all(.[];.id|startswith("n36/")|not) and
    (a("n33/SpecialPurposeGeneralBuoy")|.categoryOfSpecialPurposeMark==[50] and .colour==[6] and
      .buoyShape==3 and ."osea:incomplete"==null) and
    (a("n34/SpecialPurposeGeneralBeacon")|.categoryOfSpecialPurposeMark==[52] and
      .["osea:inferred"]==["categoryOfSpecialPurposeMark","beaconShape"]) and
    a("n37/SpecialPurposeGeneralBuoy").categoryOfSpecialPurposeMark==[50] and
    ($m["n44/Landmark"]|not) and $m["n44/LateralBuoy"] and
    (a("n45/Landmark")|.categoryOfLandmark==[17] and .function==[33]) and ($m["n46/Landmark"]|not) and
    (a("n38/SpecialPurposeGeneralBuoy")|.categoryOfSpecialPurposeMark==[52] and ."osea:incomplete"==null)'
mv "$root/translation.saved" "$OSEA_CONFIG/translation.json"
# A lighthouse mapped as a node and as a tower outline is charted once.
setup '[0,0,0.25,0.25]' -1 -1 1 0.125
window lighthouses lighthouses
rows 'INDEX(.[];.id) as $m | def a($id): $m[$id].attributes;
    ([.[]|select(.type=="Landmark")|.id|split("/")[0]]|sort)==
      ["n1","n10","n11","n13","n15","n17","n18","n2","n3","n6","n7","n9","w12","w19","w20","w21","w4","w5"] and
    ([.[]|select(.type|startswith("Light"))|.id|split("/")[0]]|sort)==
      ["n1","n12","n13","n15","n16","n17","n18","n2","n3","n6","w17","w18","w21","w3"] and
    a("n13/Landmark").featureName[0].name=="Wide Tower" and
    (a("n1/Landmark")|.featureName[0].name=="Twin Head" and (.["osea:inferred"]|index("featureName")) and
      .scaleMinimum>=349999) and
    ($m["n1/Landmark"].source|has("name")|not) and
    (a("n2/Landmark")|.featureName[0].name=="Copy Point" and .["osea:inferred"]==null) and
    a("w3/LightAllAround/0").colour==[3] and a("n7/Landmark").featureName[0].name=="Node Isle"'
# The report must add up in that cell and in the next one, which only sees
# the doubles as context. The audit refuses to publish otherwise.
accounted() {
    jq '{test:.}' "$out/test.report.json" > "$root/report"
    "$exe" compare "$root/report" "$root/report" >/dev/null
}
accounted
expect '.rejections=={"duplicate-lighthouse":9}' "$out/test.report.json"
setup '[0.25,0,0.5,0.25]' -1 -1 1 0.125
window lighthouses-context lighthouses
accounted
expect '.lighthouseTwins>0 and .rejections=={"context-only":.candidates}' "$out/test.report.json"
setup '[-0.25,0,0.5,0.25]' -1 -1 1 0.125
window anchors anchor
rows 'any(.[];.id=="w1/River" and .owner and .anchor[0]==2499999) and
    ([.[]|select(.id=="w2/River")]|length==2 and (map(select(.owner))|length)==1 and all(.[];.anchor[0]==0))'
# Every maritime=yes limit keeps its line and takes the S-101 class of its zone.
setup '[0,0,0.5,0.25]' -1 -1 1 0.005
window limits limits
rows 'INDEX(.[];.id) as $m | def a($id): $m[$id].attributes;
    ([.[]|select(.type=="TerritorialSeaArea")|.id]|sort)==
      ["w1/TerritorialSeaArea","w1/TerritorialSeaArea","w2/TerritorialSeaArea"] and
    $m["w3/StraightTerritorialSeaBaseline"] and $m["w4/ContiguousZone"] and
    $m["w5/ExclusiveEconomicZone"] and a("w6/AdministrationArea").jurisdiction==3 and
    a("w16/AdministrationArea").jurisdiction==3 and
    a("w7/AdministrationArea")["osea:incomplete"]==["jurisdiction"] and
    all(.[]|select(.id|test("^(w[1-7]|w16|r20)/"));all(.paths[];.[0]==1)) and
    ($m["r20/ExclusiveEconomicZone"].paths|length==1 and .[0][1:3]==[1400000,700000]) and
    all(.[];.id|test("^(r21|w8|w17)/")|not) and
    ([.[]|select(.id|startswith("w9/"))|.type]|unique)==["Coastline"] and
    ([.[]|select(.id|startswith("w10/"))|.type]|unique)==["RestrictedArea"] and
    $m["n1/osea:Nautical"]'
# Structures and restricted areas keep their footprint beside a limit.
rows '([.[]|select(.id=="w18/ShorelineConstruction" and .paths[0][0]==2)]|length)==1 and
    ([.[]|select(.id=="w19/RestrictedArea" and .paths[0][0]==2)]|length)==1 and
    all(.[];.type!="AdministrationArea" or (.id|startswith("w19/")|not))'
# Military practice areas on the water, with one outline each. Inland ranges
# stay out, even where a corner touches the sea.
rows 'INDEX(.[];.id) as $m | def a($id): $m[$id].attributes;
    ([.[]|select(.type=="MilitaryPracticeArea")|.id|split("/")[0]]|unique)==["w30","w31","w33","w37"] and
    a("w30/MilitaryPracticeArea").categoryOfMilitaryPracticeArea==[4] and
    (a("w31/MilitaryPracticeArea")|.categoryOfMilitaryPracticeArea==[4] and .restriction==[8]) and
    (a("w33/MilitaryPracticeArea")|.categoryOfMilitaryPracticeArea==[5] and .restriction==[8]) and
    (a("w37/MilitaryPracticeArea")|has("categoryOfMilitaryPracticeArea") or has("restriction")|not) and
    ([.[]|select(.type=="RestrictedArea")|.id|split("/")[0]|select(test("^w3"))]|unique)==["w32","w34"] and
    a("w32/RestrictedArea").restriction==[7] and a("w34/RestrictedArea").categoryOfRestrictedArea==[9] and
    all(.[];.id|test("^w(35|36|38)/")|not)'
# Unexploded ordnance, minefields and explosives dumps on the water.
rows 'INDEX(.[];.id) as $m | def a($id): $m[$id].attributes;
    ([.[]|select(.type=="CautionArea")|.id|split("/")[0]]|unique)==["n121","w40"] and
    a("w41/RestrictedArea").categoryOfRestrictedArea==[14] and
    all("w42","w43";a(.+"/DumpingGround").categoryOfDumpingGround==[4]) and
    a("w42/DumpingGround").restriction==[1] and $m["w43/RestrictedArea"] and
    all(.[];.id|test("^w4[45]/")|not)'
# OpenSeaMap spellings and shapes with an exact S-101 class.
rows 'INDEX(.[];.id) as $m | def a($id): $m[$id].attributes;
    a("n2/OffshorePlatform").categoryOfOffshorePlatform==2 and
    (a("n3/RadioCallingInPoint")|.trafficFlow==4 and .orientationValue==[236] and
      .communicationChannel==["67"]) and
    a("n4/PylonBridgeSupport").categoryOfPylon==1 and a("n5/SiloTank").categoryOfSiloTank==1 and
    a("n6/VirtualAISAidToNavigation").virtualAISAidToNavigationType==6 and $m["n7/Seagrass"] and
    a("n8/SlopingGround").categoryOfSlope==6 and a("w15/SlopeTopline").categoryOfSlope==6 and
    a("w11/OffshoreProductionArea").categoryOfOffshoreProductionArea==1 and
    a("w12/FenceWall").categoryOfFence==1 and $m["w12/FenceWall"].paths[0][0]==1 and
    $m["w13/Causeway"] and a("w14/Gate").categoryOfGate==6'
# Coastal and offshore detail with an exact S-101 class reaches the tile.
window features features
rows 'INDEX(.[];.id) as $m | def a($id): $m[$id].attributes;
    all("n1","n2","w3";. as $n|a($n+"/LandRegion").categoryOfLandRegion==[18] and $m[$n+"/LandRegion"].paths[0][0]==0) and
    a("n2/LandRegion").featureName[0].name=="Grotta Azzurra" and
    ($m["n4/Spring"]|not) and $m["n5/Spring"] and $m["w6/Helipad"].paths[0][0]==0 and
    a("n7/Checkpoint").categoryOfCheckpoint==1 and
    a("n8/SignalStationWarning").categoryOfSignalStationWarning==[12] and
    a("n15/SignalStationWarning").categoryOfSignalStationWarning==[15] and
    $m["n9/SiloTank"] and $m["n10/Crane"] and $m["n19/SeaplaneLandingArea"] and
    a("n11/UnderwaterAwashRock").waterLevelEffect==4 and $m["n12/osea:CoastalRock"] and
    a("n14/Pile").categoryOfPile==8 and a("n16/FogSignal").categoryOfFogSignal==7 and
    a("n17/Wreck").categoryOfWreck==2 and a("n20/SmallCraftFacility").categoryOfSmallCraftFacility==[2] and
    a("n22/LandRegion").categoryOfLandRegion==[19] and all(.[];.id|startswith("n18/")|not)'
# Buoys with the older plain keys keep their mark, colour and light.
rows 'INDEX(.[];.id) as $m | ($m["n13/LateralBuoy"].attributes|.categoryOfLateralMark==2 and .colour==[4]) and
    $m["n13/LightAllAround/0"].attributes.colour==[4] and ($m["n13/osea:Waterway"]|not)'
# Railways follow the waterfront band. A tunnel is charted where it meets water.
rows 'INDEX(.[];.id) as $m | def a($id): $m[$id].attributes;
    $m["w30/Railway"].paths[0][0]==1 and
    (a("w33/Tunnel")|.["osea:maximumHeight"]==12 and (has("osea:maximumLength") or has("osea:maximumBeam")|not)) and $m["w35/Dyke"] and
    all(.[];.id|test("^w(31|32|34)/")|not) and
    a("w36/DepthContour").valueOfDepthContour==10 and
    a("w37/DepthContour")["osea:incomplete"]==["valueOfDepthContour"] and
    a("w38/Obstruction").categoryOfObstruction==10 and a("w39/CableSubmarine").categoryOfCable==10 and
    $m["w40/ShorelineConstruction"] and a("w41/Dam").categoryOfDam==1 and
    (a("w65/DepthArea")|.depthRangeMinimumValue==2 and .depthRangeMaximumValue==5)'
rows 'INDEX(.[];.id) as $m | def a($id): $m[$id].attributes;
    all("w50","w51";a(.+"/Obstruction").categoryOfObstruction==6) and
    a("w50/Obstruction").natureOfSurface==[14] and a("w52/Obstruction").categoryOfObstruction==23 and
    a("w53/Vegetation").categoryOfVegetation==11 and a("w54/LandRegion").categoryOfLandRegion==[2] and
    $m["w55/osea:IntertidalArea"] and a("w56/SeabedArea").surfaceCharacteristics==[{natureOfSurface:1}] and
    a("w57/SeabedArea").surfaceCharacteristics==[{natureOfSurface:4}] and
    a("w58/LandRegion").natureOfSurface==[4] and a("w59/LandRegion").natureOfSurface==[9] and
    a("w60/Obstruction").waterLevelEffect==4 and
    a("w61/ProductionStorageArea").categoryOfProductionArea==1 and
    a("w62/ProductionStorageArea").categoryOfProductionArea==4 and
    a("w63/OffshoreProductionArea").categoryOfOffshoreProductionArea==1 and
    a("w64/RestrictedArea").categoryOfRestrictedArea==[18] and a("w66/IceArea").categoryOfIce==5 and
    $m["w67/LogPond"] and a("w68/HarbourFacility").categoryOfHarbourFacility==[6]'
# A baseline catalog may use a listed older binding set and no other.
"$exe" pack "$out" "$root/limits-pack" test
cp "$OSEA_CONFIG/bindings.json" "$root/bindings.saved"
cp "$OSEA_CONFIG/translation.json" "$root/translation.saved"
older=$(sha256sum "$OSEA_CONFIG/bindings.json" | cut -d' ' -f1)
echo >> "$OSEA_CONFIG/bindings.json"
reject "$exe" validate "$root/limits-pack/catalog.json"
jq --arg older "$older" '.compatibleBindings=[$older]' "$root/translation.saved" > "$OSEA_CONFIG/translation.json"
"$exe" validate "$root/limits-pack/catalog.json"
mv "$root/translation.saved" "$OSEA_CONFIG/translation.json"
mv "$root/bindings.saved" "$OSEA_CONFIG/bindings.json"
setup '[1,1,1.25,1.25]' -1 -1 1 0.125
[[ $("$exe" seeds "$fixture/source.osm") == r55 ]]
window refs source larger
rows '[.[]|select(.origin!=null and .origin!=[])]|length==1 and .[0].id=="r55/RestrictedArea"'
source tools/sources.sh
# Downloads retry refused connections, but a missing or oversized file fails at once.
curl() {
    local next; next=$(head -n1 "$root/curl-plan"); sed -i 1d "$root/curl-plan"
    while [[ $1 != -o ]]; do shift; done
    case $next in
        ok) printf data > "$2"; printf 200 ;;
        empty) : > "$2"; printf 200 ;;
        refused) printf 000; return 7 ;;
        missing) printf 404; return 22 ;;
        large) printf 200; return 63 ;;
    esac
}
printf '%s\n' refused refused ok > "$root/curl-plan"
OSEA_FETCH_WAIT=0 fetch https://example.org/a "$root/download"
[[ $(cat "$root/download") == data && ! -s $root/curl-plan ]]
printf '%s\n' empty ok > "$root/curl-plan"
rm "$root/download"
OSEA_FETCH_WAIT=0 fetch https://example.org/a "$root/download"
[[ $(cat "$root/download") == data && ! -s $root/curl-plan ]]
printf '%s\n' empty ok > "$root/curl-plan"
OSEA_FETCH_WAIT=1 OSEA_FETCH_WINDOW=0 reject fetch https://example.org/a "$root/download"
[[ $(cat "$root/curl-plan") == ok ]]
for failure in missing large; do
    printf '%s\n' "$failure" ok > "$root/curl-plan"
    OSEA_FETCH_WAIT=0 reject fetch https://example.org/a "$root/download"
    [[ $(cat "$root/curl-plan") == ok ]]
done
printf '%s\n' refused ok > "$root/curl-plan"
OSEA_FETCH_WAIT=1 OSEA_FETCH_WINDOW=0 reject fetch https://example.org/a "$root/download"
[[ $(cat "$root/curl-plan") == ok ]]
# tools/bands.sh runs fetch in child shells that receive only exported functions.
printf '%s\n' refused ok > "$root/curl-plan"
rm "$root/download"
(export -f fetch hash_file curl; root=$root OSEA_FETCH_WAIT=0 bash -euc 'fetch https://example.org/a "$1"' _ "$root/download")
[[ $(cat "$root/download") == data && ! -s $root/curl-plan ]]
unset -f curl
for test in extract-cache routed-inputs; do
    PYTHONDONTWRITEBYTECODE=1 python3 "tests/$test.py" > "$root/$test" 2>&1 || { cat "$root/$test"; exit 1; }
done
# A background command outlives the step that starts it and keeps its status.
(
    export RUNNER_TEMP=$root/background-test
    mkdir "$RUNNER_TEMP"
    background() { bash tools/background.sh "$@"; }
    for code in 0 7; do
        background start bash -c 'until [[ -e $1 ]]; do sleep .1; done; echo "inputs $2"; exit "$2"' _ "$RUNNER_TEMP/go$code" "$code"
        [[ ! -e $RUNNER_TEMP/background/status ]]
        touch "$RUNNER_TEMP/go$code"
        status=0
        background wait > "$RUNNER_TEMP/out" || status=$?
        [[ $status == "$code" && $(cat "$RUNNER_TEMP/out") == "inputs $code" ]]
    done
    # A killed command fails. It must not hold the job until its time limit.
    # Its child process can appear a moment after the start.
    child() { until pgrep -P "$(cat "$RUNNER_TEMP/background/pid")"; do sleep .05; done; }
    background start sleep 60
    kill "$(child)"
    status=0; background wait >/dev/null 2>&1 || status=$?
    [[ $status == 143 ]]
    background start sleep 60
    pid=$(cat "$RUNNER_TEMP/background/pid")
    sleeper=$(child)
    kill -9 "$pid"; kill "$sleeper"
    reject background wait
)
# The runtime is installed during the download. Either failure is reported.
(
    script=$PWD/tools/with-runtime.sh
    mkdir -p "$root/overlap/tools"
    cd "$root/overlap"
    # Each side waits for the other, so running them in turn would time out.
    meet='touch $1; for i in {1..100}; do [[ ! -e $2 ]] || exit $3; sleep .1; done; exit 9'
    echo "set -- runtime download \"\$RUNTIME\"; echo installed; $meet" > tools/native-runtime.sh
    overlap() { rm -f runtime download; RUNTIME=$1 bash "$script" bash -c "$meet" _ download runtime "$2"; }
    [[ $(overlap 0 0) == installed ]]
    for failure in '0 4' '5 0'; do
        status=0
        overlap $failure > log 2>&1 || status=$?
        [[ $status == "${failure//[0 ]/}" ]] && grep -q installed log
    done
)
# Freeze a real reference subset without downloading the city extract.
pbf larger city
cp "$fixture/source.osm" "$root/test0.osm"
jq -n --arg primary "$(hash_file "$root/test0.osm")" --arg city "$(hash_file "$root/city.osm.pbf")" \
    --arg filter "$(jq -er '.regions.helsinki.inputs[] | .filter // empty' config/europe.json)" '
    {regions:{test:{inputs:[{url:"https://example.org/test.osm",sha256:$primary},
        {url:"https://example.org/city.osm.pbf",sha256:$city,referencesOnly:true,filter:$filter}]}}}' \
    > "$config/europe.json"
freeze "$root" "$root" test no
expect '.test.inputs[1] | .seedRelations==1 and .matchedRelations==1 and .snapshot!=null' "$root/lock.json"
[[ $(osmium cat -f opl "$root/test-references.osm.pbf" | cut -d' ' -f1 | paste -sd,) == n1,n2,n3,w5,r55 ]]
jq '.regions.test.inputs[1].refreshUrl="https://example.org/latest/city.osm.pbf"' \
    "$config/europe.json" > "$root/refresh.json"
mv "$root/refresh.json" "$config/europe.json"
fetch() { [[ -s $2 ]]; }
freeze "$root" "$root" test yes
expect '.test.inputs[1] | .referencesOnly and .archive and .matchedRelations==1 and
    .filter=="relation-member-subset" and (.url | contains("/latest/"))' "$root/lock.json"
jq '.regions.test.inputs[1].filter="unknown"' "$config/europe.json" > "$root/invalid-filter.json"
mv "$root/invalid-filter.json" "$config/europe.json"
reject freeze "$root" "$root" test no
reject freeze "$root" "$root" test yes
