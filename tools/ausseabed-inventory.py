"""Discover candidate GA survey records; never authorize or download them.

A place-name query searches the provider's metadata and can return adjacent
or unrelated areas. Review actual footprints, ownership, redistribution,
vertical datum, file edition and native grid resolution before publishing.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import subprocess

PLACES = ["Sydney Harbour", "Pittwater", "Broken Bay", "Port Phillip",
          "Western Port", "Geelong", "Brisbane", "Moreton Bay", "Gold Coast",
          "Whitsunday", "Cairns", "Townsville", "Mackay", "Darwin", "Hobart",
          "Derwent", "Adelaide", "Fremantle", "Rottnest", "Shark Bay",
          "Ningaloo", "Houtman Abrolhos", "Kalbarri", "Margaret River"]
API = "https://ecat.ga.gov.au/geonetwork/srv/api/search/records/_search"


def query(place):
    body = {"size":100, "query":{"query_string":{"query":f'"{place}" AND bathymetry'}},
            "_source":["uuid","resourceTitleObject"]}
    data=json.loads(subprocess.check_output(
        ["curl","--fail","--silent","--show-error","--max-time","60",
         API,"-H","Content-Type: application/json","-d",json.dumps(body)]))
    return place, [{"dataset":row["_source"].get("resourceTitleObject",{}).get("default",""),
                    "uuid":row["_id"],
                    "metadata":"https://ecat.ga.gov.au/geonetwork/srv/api/records/"+row["_id"]}
                   for row in data["hits"]["hits"]]


if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("places",nargs="*",default=PLACES)
    args=parser.parse_args()
    with ThreadPoolExecutor(max_workers=4) as pool:
        print(json.dumps(dict(pool.map(query,args.places)),indent=2,ensure_ascii=False))
