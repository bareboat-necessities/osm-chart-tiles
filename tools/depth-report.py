# Copyright (c) 2026 Mikhail Grushinskiy
"""Augment CI's verified catalog report with band/source and regional coverage.

A covered chart cell is NOT a depth measurement at the named anchor; inspect
the actual footprint, rendering and source metadata for each priority area.
"""
import argparse
import json
import math
from pathlib import Path
import sys

ANCHORS = {
 "australia": {
    "Sydney Harbour":(151.25,-33.85),"Sydney Heads":(151.29,-33.83),
    "Pittwater":(151.28,-33.62),"Broken Bay":(151.34,-33.57),
    "Port Phillip":(144.8,-38.1),"Melbourne":(144.92,-37.9),
    "Geelong":(144.4,-38.12),"Western Port":(145.3,-38.36),
    "Moreton Bay":(153.29,-27.25),"Brisbane approaches":(153.3,-26.8),
    "Gold Coast":(153.43,-27.95),"Whitsundays":(148.95,-20.2),
    "Cairns":(145.8,-16.9),"Townsville":(146.9,-19.15),
    "Mackay":(149.25,-21.05),"Fremantle":(115.72,-32.06),
    "Rottnest":(115.53,-32.0),"Shark Bay":(113.72,-25.9),
    "Ningaloo":(113.8,-22.7),"Houtman Abrolhos":(113.8,-28.75),
    "Kalbarri":(114.05,-27.7),"Margaret River coast":(114.97,-33.97),
    "Hobart and Derwent":(147.37,-42.95),"Darwin":(130.81,-12.45),
    "Adelaide and Gulf St Vincent":(138.18,-35.0)
 },
 "japan":{
    "Tokyo Bay":(139.85,35.45),"Yokohama":(139.69,35.45),
    "Osaka Bay":(135.18,34.55),"Kobe":(135.2,34.67),
    "Ise Bay":(136.78,34.84),"Nagoya":(136.88,35.0),
    "Hiroshima":(132.41,34.3),"Seto Inland Sea":(133.4,34.17),
    "Nagasaki":(129.83,32.71),"Fukuoka":(130.35,33.63),
    "Kagoshima":(130.62,31.5),"Hokkaido":(141.4,42.95),
    "Okinawa":(127.68,26.25),"Miyako":(125.27,24.8),
    "Yaeyama":(124.14,24.35),"Amami":(129.5,28.4),
    "Continental slope":(142.5,34.0),"Japan Trench":(144.0,38.0)
 },
 "europe":{
    "Helgoland":(7.88,54.18),"Sylt":(7.95,55.0),
    "German Bight":(7.6,54.4),"Cuxhaven":(8.72,53.88),
    "Kiel":(10.19,54.38),"Luebeck Bay":(10.9,54.0),
    "Rostock":(12.05,54.16),"Ruegen":(13.6,54.5),
    "Wadden Sea":(5.2,53.2),"Zeeland":(3.6,51.44),
    "Amsterdam":(4.9,52.43),"Rotterdam":(4.01,51.99),
    "Oslofjord":(10.65,59.65),"Bergen":(5.22,60.4),
    "Stockholm":(18.3,59.35),"Helsinki":(24.95,60.12),
    "Gulf of Finland":(26.,59.8),"Saimaa":(28.3,61.5),
    "Balearics":(3.39,39.6),"Gulf of Lions":(4.9,43.0),
    "Adriatic":(13.5,44.9),"Aegean":(25.0,37.0)
 }
}


def report(catalog, market, registry):
    rows = {}
    by_source = {}
    totals = {}
    bands = {}
    for tile in catalog["tiles"]:
        b = int(tile["id"][1])
        depth = tile.get("depth")
        sources = sorted(depth.get("sources", {depth.get("source"):depth.get("datum")})) if depth else []
        rows[tile["id"]] = sources
        if not depth:
            continue
        totals[depth["sha256"]] = depth["bytes"]
        for logical in range(b, b+len(tile["features"])):
            item=bands.setdefault(logical, {"tiles":0,"sources":set()})
            item["tiles"]+=1
            item["sources"].update(sources)
            for key in sources:
                by_source.setdefault(key,{}).setdefault(logical,0)
                by_source[key][logical]+=1
    anchors = {}
    for name,(lon,lat) in ANCHORS[market].items():
        evidence={}
        for i,band in enumerate(catalog["bands"],1):
            # B5 shares the physical B4 attachment; same logical depth data.
            physical=min(i,4)
            step=band["grid"]
            cell=f"b{physical}_{round(math.floor(lon/step)*step*1e7)}_{round(math.floor(lat/step)*step*1e7)}.osea"
            evidence[str(i)]={"geography":cell in rows,"sources":rows.get(cell,[])}
        anchors[name]=evidence
    registered = {r["dataset"] for r in registry if r["region"]==market and
                  r["redistribution"]=="approved" and not r.get("localOnly")}
    return {
      "interpretation":"Cell coverage only, not depth/accuracy at an anchor. B5 shares B4 geometry.",
      "depthBytes":sum(totals.values()),
      "uniqueDepthPacks":len(totals),
      "logicalBands":{str(i):{"tiles":bands.get(i,{}).get("tiles",0),
                                    "sources":sorted(bands.get(i,{}).get("sources",set()))}
                      for i in range(1,6)},
      "sourceTileCounts":by_source,
      "approvedSourcesWithoutContributions":sorted(registered-set(by_source)),
      "priorityAreaCells":anchors,
    }


if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("market",choices=ANCHORS)
    parser.add_argument("catalog",type=Path)
    args=parser.parse_args()
    # Existing coverage evidence on stdin, preserved in its original report.
    evidence=json.load(sys.stdin)
    registry=json.loads((Path(__file__).resolve().parents[1]/"config/bathymetry.json").read_text())
    evidence["bathymetry"]=report(json.loads(args.catalog.read_text()),args.market,registry)
    print(json.dumps(evidence,indent=2,ensure_ascii=False))
