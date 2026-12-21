"""Public Pacific supplements may contain only reviewed, region-bound derivatives."""
import hashlib
import json
from pathlib import Path
import re
import sys

REGISTRY = Path(__file__).resolve().parents[1]/"config/bathymetry.json"


def require(condition):
    if not condition:
        raise ValueError("Unapproved depth supplement")


def verify(market, path, check_files=False):
    catalog = json.loads(path.read_text())
    registry = {s["dataset"]:s for s in json.loads(REGISTRY.read_text())
                if s["region"]==market and s["redistribution"]=="approved"
                and s["navigationSuitable"] is False}
    headers = catalog.get("hydrography",{})
    require(isinstance(headers,dict) and not catalog.get("localEvaluation"))
    used = set()
    for tile in catalog["tiles"]:
        if "depth" not in tile:
            continue
        d = tile["depth"]
        band = catalog["assets"][tile["pack"]]["band"]
        require(1<=band<=4 and re.fullmatch("[a-f0-9]{64}",d["sha256"]) and
                type(d["bytes"]) is int and 0<d["bytes"]<=4194304)
        if "sources" in d:
            sources=d["sources"]
            require(set(d)=={"sources","bytes","sha256"} and isinstance(sources,dict)
                    and 2<=len(sources)<=16)
        else:
            require(set(d)=={"source","datum","bytes","sha256"})
            sources={d["source"]:d["datum"]}
        for key,datum in sources.items():
            source=registry[key]
            require(source["bands"][band-1] and datum==source["datum"])
            header=dict(headers[key])
            require(re.fullmatch("[a-f0-9]{64}",header.pop("processingSha256")) and header==source)
            _,x,y=tile["id"].removesuffix(".osea").split("_")
            x,y=int(x)/1e7,int(y)/1e7
            step=catalog["bands"][band-1]["grid"]
            w,s,e,n=source["bounds"]
            require(x<e and y<n and x+step>w and y+step>s)
            used.add(key)
        if check_files:
            pack=path.parent/(d["sha256"]+".depth.pack")
            require(not pack.is_symlink() and pack.stat().st_size==d["bytes"] and
                    hashlib.sha256(pack.read_bytes()).hexdigest()==d["sha256"])
    require(used==set(headers) and (bool(used)==("hydrography" in catalog)))


if __name__=="__main__":
    verify(sys.argv[1],Path(sys.argv[2]),"--files" in sys.argv)
