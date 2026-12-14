import sys, tempfile, subprocess, json, shutil
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from generate import *
from audit import audit
from distribution import assemble, validate as verify_catalog, install, serial, sha
from xml.etree.ElementTree import Element, SubElement, tostring


def fixture(path):
    root = Element("osm", version="0.6")

    def add(typ, i, tags={}, version=1, **attrs):
        obj = SubElement(root, typ, id=str(i), version=str(version), **attrs)
        for k, v in tags.items():
            SubElement(obj, "tag", k=k, v=v)
        return obj

    def node(i, x, y, tags={}, v=1):
        add("node", i, tags, v, lon=str(x), lat=str(y))

    def way(i, refs, tags={}):
        w = add("way", i, tags)
        for n in refs:
            SubElement(w, "nd", ref=str(n))

    def polygon(i, b, tags={}):
        nodes = []
        for j, (x, y) in enumerate(list(box(*b).exterior.coords)[:-1]):
            nodes.append(100 * i + j)
            node(nodes[-1], x, y)
        way(i, nodes + nodes[:1], tags)

    node(
        1,
        4.25,
        52.1,
        {
            "waterway": "fuel",
            "man_made": "pier",
            "fuel:diesel": "yes",
            "opening_hours": "24/7",
            "contact:phone": "sample",
            "access": "customers",
            "seasonal": "summer",
        },
        2,
    )
    node(
        2,
        4.249,
        52.1,
        {
            "seamark:type": "buoy_lateral",
            "seamark:buoy_lateral:category": "port",
            "seamark:topmark:shape": "cylinder",
            "seamark:light:1:sector_start": "0",
            "seamark:light:1:sector_end": "180",
            "seamark:light:1:range": "20",
            "seamark:light:1:character": "Fl",
            "seamark:light:1:colour": "red",
            "seamark:light:2:sector_start": "180",
            "seamark:light:2:sector_end": "360",
            "seamark:light:2:colour": "green",
            "seamark:light:2:character": "Oc",
        },
    )
    node(
        3,
        4.35,
        52.15,
        {
            "seamark:type": "unlisted",
            "seamark:future": "unknown",
            "depth": "0",
            "lit": "no",
        },
    )
    node(
        4,
        4.3,
        52.1,
        {
            "seamark:type": "small_craft_facility",
            "seamark:small_craft_facility:category": "fuel_station",
        },
    )
    polygon(
        10,
        [4.20, 52.05, 4.30, 52.15],
        {"leisure": "marina", "vhf": "16", "name": "West"},
    )
    polygon(11, [4.1, 52.01, 4.46, 52.23])
    polygon(12, [4.12, 52.02, 4.13, 52.04])
    polygon(13, [4.05, 52.14, 4.06, 52.15], {"building": "yes", "waterway": "boatyard"})
    polygon(
        14,
        [4.1996, 52.1, 4.1998, 52.11],
        {"building": "warehouse", "addr:street": "hidden"},
    )
    polygon(15, [4.11, 52.1, 4.12, 52.11], {"building": "yes"})
    polygon(16, [4.17, 52.1, 4.18, 52.11], {"boundary": "marine_protected_area"})
    node(17, 4.18, 52.18)
    node(18, 4.29, 52.18)
    way(19, [17, 18], {"bridge": "yes", "highway": "primary", "maxheight": "3.6"})
    way(20, [17, 18], {"bridge": "yes", "maxheight:marine": "6.5"})
    way(21, [17, 9999], {"waterway": "river"})
    r = add(
        "relation",
        11,
        {
            "boundary": "protected_area",
            "type": "multipolygon",
            "leisure": "nature_reserve",
            "anchoring": "no",
            "authority": "unit",
            "fishing:conditional": "no @ (May)",
        },
    )
    for i, role in [(11, "outer"), (12, "inner")]:
        SubElement(r, "member", type="way", ref=str(i), role=role)
    path.write_bytes(tostring(root))


class World:
    def compose(self, w, water, islands):
        land = box(3, 51, 4.2, 53).intersection(w)
        return [(land, w.difference(land))] * 5


def test(root, reader, cli):
    for cat, expected in [
        (None, "osea:Mooring"),
        ("buoy", "MooringBuoy"),
        ("deviation_dolphin", "Dolphin"),
        ("pile", "Pile"),
        ("bollard", "Bollard"),
    ]:
        assert classify(
            {"seamark:type": "mooring", "seamark:mooring:category": cat}
        ) == [expected]
    assert classify({"amenity": "ferry_terminal", "ferry": "yes"}) == [
        "HarbourFacility"
    ]
    assert attributes(
        "UnderwaterAwashRock",
        {"seamark:type": "rock", "seamark:rock:water_level": "submerged"},
    ) == {"waterLevelEffect": 3}
    p = root / "fixture.osm"
    fixture(p)
    db = Store(root / "objects.sqlite")
    db.load([p, p])
    grid, levels, rows, report = prepare(
        db, World(), [4.01, 52.01, 4.49, 52.24], 50, 0.25
    )
    assert report["rejections"]["missing-reference"] == 1
    assert db.geometry("r11").interiors
    assert not is_water({"leisure": "marina"}) and not is_water(
        {"boundary": "marine_protected_area"}
    )
    assert levels[-1][0].covers(Point(4.15, 52.08))

    def read(f, extra=[]):
        r = subprocess.run([cli, f, "--dump", *extra], capture_output=True, check=True)
        return [json.loads(line) for line in r.stdout.splitlines()]

    allrows = []
    tiles_out = []
    for b in grid:
        data = pack_tile(b, blocks(b, levels, rows, False), 19)
        name = tile_id(b) + ".osea"
        f = root / name
        f.write_bytes(data)
        subprocess.run([reader, f], check=True)
        decoded = read(f)
        allrows += decoded
        ids = {r["id"] for r in decoded}
        for scale in [1000, 10000, 50000, 100000, 1000000, 20000000]:
            new = {r["id"] for r in read(f, ["--scale", str(scale)])}
            assert new <= ids and any("/UnsurveyedArea" in i for i in new)
            ids = new
        for bad in [
            data[:-1],
            b"bad",
            data[:4] + b"XX" + data[6:],
            data[:-1] + bytes([data[-1] ^ 1]),
        ]:
            corrupt = root / "bad.osea"
            corrupt.write_bytes(bad)
            assert (
                subprocess.run(
                    [cli, corrupt, "--verify"], capture_output=True
                ).returncode
                != 0
            )
        tiles_out.append(
            dict(
                bounds=b,
                display=b,
                id=name,
                length=len(data),
                sha256=sha(data),
                features=len(decoded),
            )
        )
    m = {r["id"]: r for r in allrows}
    assert (
        "w14/Building" in m
        and "w15/Building" not in m
        and "addr:street" not in m["w14/Building"]["source"]
    )
    assert (
        "w13/SmallCraftFacility" in m
        and "w19/SpanFixed" not in m
        and "w19/Bridge" in m
        and "w20/SpanFixed" in m
    )
    assert m["w10/HarbourFacility"]["attributes"]["categoryOfHarbourFacility"] == [5]
    for n in [1, 4]:
        assert m[f"n{n}/SmallCraftFacility"]["attributes"][
            "categoryOfSmallCraftFacility"
        ] == [13]
    assert (
        m["n1/SmallCraftFacility"]["source"]["seasonal"] == "summer"
        and "n1/ShorelineConstruction" in m
    )
    assert sum(r["owner"] for r in allrows if r["id"].startswith("n1/")) == 1
    assert ["AdditionalInformation", "n1/ContactDetails"] in m["n1/SmallCraftFacility"][
        "links"
    ]
    assert m["n3/osea:Nautical"]["source"]["depth"] == "0"
    assert m["w16/RestrictedArea"]["attributes"]["restriction"] == [None]
    zones = [r for r in allrows if r["id"] == "r11/RestrictedArea"]
    assert len(zones) == 2 and sum(r["owner"] for r in zones) == 1
    assert zones[0]["attributes"] == zones[1]["attributes"] and zones[0]["attributes"][
        "restriction"
    ] == [1]
    assert any(p[0] == 3 for z in zones for p in z["paths"])
    for z in zones:
        assert all(set(p[1::2]) != {42500000} for p in z["edges"])
    assert {
        y for p in zones[0]["paths"] for x, y in zip(p[1::2], p[2::2]) if x == 42500000
    } == {
        y for p in zones[1]["paths"] for x, y in zip(p[1::2], p[2::2]) if x == 42500000
    }
    light = m["n2/LightSectored/sectors"]
    buoy = m["n2/LateralBuoy"]
    assert ["StructureEquipment", light["id"]] in buoy["links"]
    assert light["attributes"]["scaleMinimum"] == buoy["attributes"]["scaleMinimum"]
    assert (
        len(light["attributes"]["sectorCharacteristics"]) == 2
        and buoy["attributes"]["topmark"]["topmarkDaymarkShape"] == 5
    )
    assert light == read(root / tiles_out[0]["id"], ["--id", light["id"]])[0]
    # Simulate a damaged stable entry point with a viable previous generation.
    release = root / "release"
    release.mkdir()
    data = b"".join((root / t["id"]).read_bytes() for t in tiles_out)
    name = sha(data) + ".pack"
    (release / name).write_bytes(data)
    offset = 0
    for t in tiles_out:
        t.update(pack=name, offset=offset)
        offset += t["length"]
    cat = dict(
        format=1,
        schema=1,
        extensions=1,
        grid=0.25,
        tiles=tiles_out,
        assets={name: dict(url=BASE + name, bytes=len(data), sha256=sha(data))},
    )
    cat["generation"] = sha(serial(cat))
    (release / "previous.json").write_bytes(serial(cat))
    (release / "catalog.json").write_bytes(b"{")

    def local(item, path):
        shutil.copyfile(release / item["url"].split("/")[-1], path)

    cache = root / "install"
    install(cache, local)
    subprocess.run([cli, cache / "catalog.json", "--verify"], check=True)
    extracted = root / "loose"
    subprocess.run([cli, cache / "catalog.json", "--extract", extracted], check=True)
    for tile in tiles_out:
        path = extracted / tile["id"]
        assert path.read_bytes() == (root / tile["id"]).read_bytes()
        assert len(read(path, ["--surfaces-only", "--level", "0"])) >= 1
        assert all(r["origin"] for r in read(path, ["--features-only"]))
    for args in [
        ["--extract", extracted],
        ["--repeat", "0"],
        ["--scale", "-1"],
        ["--level", "5"],
        ["--features-only", "--surfaces-only"],
    ]:
        assert subprocess.run([cli, cache / "catalog.json", *args]).returncode != 0
    result = audit(cache)
    assert result["counts"]["partitions"] == 10
    assert result["counts"]["sharedEdges"] == 5
    assert result["counts"]["anchors"] == sum(r["owner"] for r in allrows)
    (release / name).write_bytes(b"bad")
    try:
        install(root / "fresh", local)
    except ValueError:
        pass
    else:
        raise AssertionError("corrupt pack accepted")
    assert not (root / "fresh/catalog.json").exists()


if __name__ == "__main__":
    from distribution import BASE

    with tempfile.TemporaryDirectory() as tmp:
        test(Path(tmp), *sys.argv[1:])
