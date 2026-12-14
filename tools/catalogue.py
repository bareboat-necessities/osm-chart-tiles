"""Compile a minimal binding index for validating the community subset."""

import xml.etree.ElementTree as ET
import json, sys, hashlib, zipfile
from pathlib import Path


def extract(xml):
    root = ET.fromstring(xml)
    for e in root.iter():
        e.tag = e.tag.split("}")[-1]
    if root.findtext("versionNumber") != "2.1.0":
        raise ValueError("unexpected FC edition")
    kinds = {}
    for group in root:
        for node in group:
            ident = node.findtext("code")
            if not ident:
                continue
            fields = {}
            for item in node:
                a = item.find("attribute")
                if a is not None:
                    name = a.get("ref")
                    fields[name] = [
                        int(item.findtext(".//lower")),
                        int(item.findtext(".//upper") or 0),
                        [int(n.text) for n in item.findall("./permittedValues/value")],
                    ]
            if fields:
                kinds[ident] = fields
    return kinds


if __name__ == "__main__":
    p = Path(sys.argv[1])
    if zipfile.is_zipfile(p):
        with zipfile.ZipFile(p) as z:
            files = [
                n for n in z.namelist() if n.lower().endswith(".xml") and "2.1.0" in n
            ]
            if len(files) != 1:
                raise ValueError("expected a single 2.1.0 FC")
            data = z.read(files[0])
    else:
        data = p.read_bytes()
    print("XML sha256", hashlib.sha256(data).hexdigest(), file=sys.stderr)
    kinds = extract(data)
    from model import MARKS

    names = {name for name in MARKS.values() if not name.startswith("osea:")} | set(
        "UnsurveyedArea LandArea SeaAreaNamedWaterArea LandRegion LightAllAround LightSectored SpanOpening SpanFixed River Canal Tideway Dam Building HarbourFacility sectorCharacteristics lightSector sectorLimit sectorLimitOne sectorLimitTwo rhythmOfLight featureName topmark verticalClearanceFixed verticalClearanceClosed verticalClearanceOpen".split()
    )
    output = {}
    for k in sorted(names):
        group = kinds[k]
        output[k] = {
            a: v
            for a, v in group.items()
            if v[0]
            or a
            in "waterLevelEffect valueOfSounding restriction communicationChannel categoryOfHarbourFacility categoryOfSmallCraftFacility categoryOfRestrictedArea categoryOfShorelineConstruction signalPeriod signalGroup majorLight colour valueOfNominalRange topmark sectorLimit openingBridge featureName nameUsage scaleMinimum".split()
        }
    print(json.dumps(output, sort_keys=True, separators=(",", ":")))
