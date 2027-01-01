# Copyright (c) 2026 Mikhail Grushinskiy
"""Discover candidate GA survey records; never authorize or download them.

A place-name query searches the provider's metadata and can return adjacent
or unrelated areas. Review actual footprints, ownership, redistribution,
vertical datum, file edition and native grid resolution before publishing.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import subprocess
import sys

PLACES = ["Sydney Harbour", "Pittwater", "Broken Bay", "Port Phillip",
          "Western Port", "Geelong", "Brisbane", "Moreton Bay", "Gold Coast",
          "Whitsunday", "Cairns", "Townsville", "Mackay", "Darwin", "Hobart",
          "Derwent", "Adelaide", "Fremantle", "Rottnest", "Shark Bay",
          "Ningaloo", "Houtman Abrolhos", "Kalbarri", "Margaret River"]
API = "https://ecat.ga.gov.au/geonetwork/srv/api/search/records/_search"


def query(place):
    body = {"size":100, "query":{"query_string":{"query":f'"{place}" AND bathymetry'}},
            "_source":["uuid","resourceTitleObject"]}
    try:
        raw=subprocess.check_output(
            ["curl","--fail","--silent","--show-error","--max-time","60",
             "--retry","5","--retry-delay","2","--retry-all-errors",
             API,"-H","Content-Type: application/json","-d",json.dumps(body)])
        data=json.loads(raw)
        rows=[{"dataset":row["_source"].get("resourceTitleObject",{}).get("default",""),
               "uuid":row["_id"],
               "metadata":"https://ecat.ga.gov.au/geonetwork/srv/api/records/"+row["_id"]}
              for row in data["hits"]["hits"]]
        return place, {"status":"ok","candidates":rows}
    except (subprocess.CalledProcessError, json.JSONDecodeError, KeyError) as error:
        return place, {"status":"error","error":type(error).__name__,"candidates":[]}


if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("places",nargs="*",default=PLACES)
    args=parser.parse_args()
    with ThreadPoolExecutor(max_workers=2) as pool:
        results=dict(pool.map(query,args.places))
    print(json.dumps(results,indent=2,ensure_ascii=False))
    if any(row["status"] != "ok" for row in results.values()):
        print("One or more provider queries failed; do not treat this inventory as complete.",
              file=sys.stderr)
        raise SystemExit(2)
