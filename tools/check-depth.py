# Copyright (c) 2026 Mikhail Grushinskiy
"""Public supplements may contain only reviewed, region-bound derivatives."""
import hashlib
import json
from pathlib import Path
import re
import sys

REGISTRY = Path(__file__).resolve().parents[1]/"config/bathymetry.json"


def require(condition):
    if not condition:
        raise ValueError("Unapproved depth supplement")


# These three HE622 survey footprints are inseparable. Bind all fields,
# including credits, input digest, datum, restrictions and survey dates.
HE622 = {
    "b4_77500000_540000000.osea": "PANGAEA.972152",
    "b4_77500000_550000000.osea": "PANGAEA.972153",
    "b4_80000000_550000000.osea": "PANGAEA.972153",
}
SURVEY_HEADERS = {
    "PANGAEA.972152": "008e8a9c79a5a194d74dd391b0b9284aa30808eaf19e99f5152338643a56c770",
    "PANGAEA.972153": "09b3c18b76ad3bb25f20bbc9d830ce2616402f059f7d393359936606ae2e8a04"
}


def verify(market, path, check_files=False):
    catalog = json.loads(path.read_text())
    registry = {s["dataset"]:s for s in json.loads(REGISTRY.read_text())
                if s["region"]==market and s["redistribution"]=="approved"
                and not s.get("localOnly") and s["navigationSuitable"] is False}
    headers = catalog.get("hydrography",{})
    require(isinstance(headers,dict) and not catalog.get("localEvaluation"))
    used = set()
    surveys = set()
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
            if key in SURVEY_HEADERS:
                require(market == "europe" and band == 4 and datum == "MSL" and
                        HE622.get(tile["id"]) == key and len(sources) == 1 and
                        tile["id"] not in surveys)
                raw = json.dumps(headers[key],sort_keys=True,separators=(",",":")).encode()
                require(hashlib.sha256(raw).hexdigest() == SURVEY_HEADERS[key])
                surveys.add(tile["id"])
                used.add(key)
                continue
            require(key in registry)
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
    if market == "europe" and used:
        require(surveys == set(HE622))
    require(used==set(headers) and (bool(used)==("hydrography" in catalog)))


def coverage_floor(prior, candidate):
    """A reviewed model expansion may replace layers, not lose depth cells."""
    before=json.loads(prior.read_text())
    after=json.loads(candidate.read_text())
    covered={row["id"] for row in after["tiles"] if row.get("depth")}
    lost={row["id"] for row in before["tiles"] if row.get("depth")} - covered
    if lost:
        raise ValueError(f"Depth coverage regressed in {len(lost)} cells, including {min(lost)}")


if __name__=="__main__":
    verify(sys.argv[1],Path(sys.argv[2]),"--files" in sys.argv)
    if "--coverage-floor" in sys.argv:
        coverage_floor(Path(sys.argv[sys.argv.index("--coverage-floor")+1]), Path(sys.argv[2]))
