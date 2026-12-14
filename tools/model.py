"""Community mapping profile. The source dictionary is always authoritative."""

import re
from collections import Counter, defaultdict
from bisect import bisect_right
from objects import is_water
from spatial import *

LADDER = [
    999,
    1999,
    2999,
    3999,
    7999,
    11999,
    17999,
    21999,
    29999,
    44999,
    59999,
    89999,
    119999,
    179999,
    259999,
    349999,
    499999,
    699999,
    999999,
    1499999,
    3499999,
    4999999,
    9999999,
    19999999,
]


@lru_cache(None)
def table(s):
    return dict(x.split("=") for x in s.split())


MARKS = table("""
buoy_lateral=LateralBuoy buoy_cardinal=CardinalBuoy buoy_special_purpose=SpecialPurposeGeneralBuoy
buoy_safe_water=SafeWaterBuoy buoy_isolated_danger=IsolatedDangerBuoy buoy_installation=InstallationBuoy
buoy_emergency_wreck_marking=EmergencyWreckMarkingBuoy beacon_lateral=LateralBeacon beacon_cardinal=CardinalBeacon
beacon_special_purpose=SpecialPurposeGeneralBeacon beacon_safe_water=SafeWaterBeacon beacon_isolated_danger=IsolatedDangerBeacon
light_vessel=LightVessel light_float=LightFloat lighthouse=Landmark fog_signal=FogSignal daymark=Daymark
ais=PhysicalAISAidToNavigation virtual_ais=VirtualAISAidToNavigation radar_reflector=RadarReflector
radar_transponder=RadarTransponderBeacon wreck=Wreck rock=UnderwaterAwashRock obstruction=Obstruction pile=Pile
caution_area=CautionArea precautionary_area=PrecautionaryArea fairway=Fairway navigation_line=NavigationLine
recommended_track=RecommendedTrack recommended_route_centreline=RecommendedRouteCentreline
recommended_traffic_lane=RecommendedTrafficLanePart two-way_route=TwoWayRoutePart deep_water_route=DeepWaterRoutePart
deep_water_route_centreline=DeepWaterRouteCentreline inshore_traffic_zone=InshoreTrafficZone
separation_zone=SeparationZoneOrLine separation_line=SeparationZoneOrLine separation_lane=TrafficSeparationSchemeLanePart
separation_boundary=TrafficSeparationSchemeBoundary separation_roundabout=TrafficSeparationSchemeRoundabout
separation_crossing=TrafficSeparationSchemeCrossing ferry_route=FerryRoute anchorage=AnchorageArea
mooring_buoy=MooringBuoy mooring_area=MooringArea mooring=osea:Mooring anchor_berth=AnchorBerth berth=Berth harbour=HarbourFacility harbour_facility=HarbourFacility
harbour_basin=DockArea small_craft_facility=SmallCraftFacility restricted_area=RestrictedArea
lock_basin=LockBasin gate=Gate bridge=Bridge cable_overhead=CableOverhead pipeline_overhead=PipelineOverhead
cable_submarine=CableSubmarine pipeline_submarine=PipelineSubmarineOnLand shoreline_construction=ShorelineConstruction
pontoon=Pontoon dolphin=Dolphin bollard=Bollard dry_dock=DryDock floating_dock=FloatingDock crane=Crane
rescue_station=RescueStation coastguard_station=CoastGuardStation radio_station=RadioStation
landmark=Landmark hulk=Hulk weed=WeedKelp seabed_area=SeabedArea building=Building sea_area=SeaAreaNamedWaterArea sounding=Sounding depth_contour=DepthContour
distance_mark=DistanceMark pilot_boarding=PilotBoardingPlace offshore_platform=OffshorePlatform
signal_station_traffic=SignalStationTraffic signal_station_warning=SignalStationWarning
""")
SHORE = {
    "breakwater": 1,
    "groyne": 2,
    "pier": 4,
    "jetty": 4,
    "wharf": 6,
    "seawall": 10,
    "sea_wall": 10,
    "slipway": 13,
    "quay": 22,
}
CRAFT = {
    "visitor_berth": 1,
    "visitors_berth": 1,
    "boat_hoist": 3,
    "boatyard": 5,
    "water_tap": 12,
    "fuel_station": 13,
    "electricity": 14,
    "pump_out": 26,
    "sewage_pump_out_station": 26,
    "slipway": 28,
    "repair": 32,
}
COLORS = dict(
    zip(
        "white black red green blue yellow grey brown amber violet orange magenta pink".split(),
        range(1, 14),
    )
)
TOP = {
    "cone, point up": 1,
    "cone, point down": 2,
    "sphere": 3,
    "2 spheres": 4,
    "cylinder": 5,
    "x-shape": 7,
    "2 cones point together": 10,
    "2 cones base together": 11,
    "2 cones up": 13,
    "2 cones down": 14,
    "square": 19,
    "circle": 26,
}
RHYTHM = {
    "F": 1,
    "Fl": 2,
    "LFl": 3,
    "Q": 4,
    "VQ": 5,
    "UQ": 6,
    "Iso": 7,
    "Oc": 8,
    "Mo": 12,
    "Al": 28,
}
HAZARDS = {
    "Wreck",
    "Obstruction",
    "UnderwaterAwashRock",
    "CautionArea",
    "osea:Shoal",
    "Sounding",
    "FoulGround",
}


def number(value):
    if (
        value is not None
        and re.fullmatch(r"[0-9]+(?:\.[0-9]+)?", value)
        and float(value) < 1e6
    ):
        return float(value)


def classify(t):
    """Return all applicable roles, before applying any ordinary context filters."""
    m = t.get("seamark:type", "")
    w = t.get("waterway")
    a = t.get("amenity")
    man = t.get("man_made")
    natural = t.get("natural")
    boat = (
        t.get("boat") in ("yes", "designated", "permissive", "customers", "private")
        or t.get("motorboat") == "yes"
    )
    kinds = []
    if m == "mooring":
        category = t.get("seamark:mooring:category")
        kinds.append(
            {
                "pile": "Pile",
                "bollard": "Bollard",
                "mooring_buoy": "MooringBuoy",
                "buoy": "MooringBuoy",
                "dolphin": "Dolphin",
                "deviation_dolphin": "Dolphin",
                "mooring_dolphin": "Dolphin",
            }.get(category, "osea:Mooring")
        )
    elif m in MARKS:
        kinds.append(MARKS[m])
    if man == "crane" and t.get("crane:type") in (
        "ship_lift",
        "boat_lift",
        "travel_lift",
    ):
        kinds.extend(["Crane", "SmallCraftFacility"])
    if man in SHORE or w in SHORE or t.get("leisure") == "slipway":
        kinds.append("ShorelineConstruction")
    if t.get("floating") == "yes" and man == "pier":
        kinds = ["Pontoon" if x == "ShorelineConstruction" else x for x in kinds]
    for v, mapping in [
        (
            man,
            table(
                "pontoon=Pontoon dolphin=Dolphin bollard=Bollard lighthouse=Landmark harbour=HarbourFacility shipyard=HarbourFacility pier_dolphin=Dolphin"
            ),
        ),
        (
            w,
            table(
                "river=River canal=Canal tidal_channel=Tideway dock=DockArea basin=DockArea lock_gate=Gate lock=LockBasin boatyard=SmallCraftFacility fairway=Fairway fuel=SmallCraftFacility weir=Dam dam=Dam"
            ),
        ),
        (
            natural,
            table(
                "bay=SeaAreaNamedWaterArea strait=SeaAreaNamedWaterArea cape=LandRegion headland=LandRegion shoal=osea:Shoal reef=osea:Shoal"
            ),
        ),
        (
            t.get("emergency"),
            table(
                "lifeboat_station=RescueStation coast_guard=CoastGuardStation coastguard=CoastGuardStation"
            ),
        ),
    ]:
        if v in mapping:
            kinds.append(mapping[v])
    if (
        t.get("leisure") == "marina"
        or t.get("harbour") not in (None, "no")
        or t.get("landuse") == "harbour"
        or a == "ferry_terminal"
        or t.get("industrial") in ("port", "shipyard")
        or "seamark:harbour:category" in t
    ):
        kinds.append("HarbourFacility")
    if (
        (a == "fuel" and (boat or t.get("fuel:marine") == "yes"))
        or "seamark:small_craft_facility:category" in t
        or t.get("seamark:small_craft_facility") == "fuel_station"
        or w in ("pump_out", "boat_lift", "boat_repair", "water_point")
        or t.get("shop") == "boat_repair"
        or (
            a in ("drinking_water", "sanitary_dump_station", "charging_station")
            and boat
        )
    ):
        kinds.append("SmallCraftFacility")
    if m != "mooring" and t.get("mooring") not in (None, "no"):
        kinds.append("osea:Mooring")
    if "berth" in t or w == "berth":
        kinds.append("Berth")
    if t.get("route") == "ferry" or t.get("ferry") in ("cable", "chain", "free_moving"):
        kinds.append("FerryRoute")
    if t.get("lock") == "yes":
        kinds.append("LockBasin")
    if t.get("place") in ("island", "islet"):
        kinds.append("LandArea")
    if (
        t.get("place") in ("city", "town")
        and t.get("name")
        and not t.get("boundary")
        and not t.get("type")
    ):
        # Retain orientation names, not administrative boundary relations.
        kinds.append("LandRegion")
    if (
        t.get("boundary")
        in ("protected_area", "marine_protected_area", "national_park")
        or t.get("leisure") == "nature_reserve"
        or "protect_class" in t
        or any(
            k in t
            for k in [
                "anchoring",
                "maxspeed:boat",
                "fishing:conditional",
                "boat:conditional",
                "motorboat:conditional",
            ]
        )
    ):
        kinds.append("RestrictedArea")
    if (
        t.get("bridge") not in (None, "no")
        or man == "bridge"
        or any(
            x in t
            for x in (
                "maxheight:marine",
                "maxheight:boat",
                "seamark:bridge:clearance_height",
            )
        )
    ):
        kinds.append("Bridge")
    if any(
        t.get(k) == "no" for k in ("boat", "motorboat", "fishing", "entry")
    ) and not t.get("highway"):
        kinds.append("RestrictedArea")
    if t.get("power") in ("line", "minor_line"):
        kinds.append("CableOverhead")
    if man == "pipeline" and t.get("location") == "overhead":
        kinds.append("PipelineOverhead")
    if t.get("building") == "lighthouse":
        kinds.append("Landmark")
    if is_water(t) and not kinds:
        if t.get("name") and t.get("water") in ("lagoon", "sea", "bay", "strait"):
            kinds.append("SeaAreaNamedWaterArea")
        else:
            kinds.append("osea:Water")
    for equipment in (
        "daymark",
        "radar_reflector",
        "radar_transponder",
        "fog_signal",
        "ais",
    ):
        if any(
            k.startswith("seamark:" + equipment + ":")
            or (k == "seamark:" + equipment and v == "yes")
            for k, v in t.items()
        ):
            kinds.append(MARKS[equipment])
    if m in ("light", "light_minor", "light_major") or any(
        k.startswith("seamark:light:") for k in t
    ):
        kinds.append("light")
    if (m and m not in MARKS and m not in ("light", "light_minor", "light_major")) or (
        not kinds
        and (
            boat
            or any(
                k.startswith(("seamark:", "vhf:", "mooring:", "boat:", "marine:"))
                for k in t
            )
            or "maxdraught" in t
        )
    ):
        kinds.append("osea:Nautical")
    if not kinds and t.get("building") not in (
        None,
        "no",
        "construction",
        "roof",
        "ruins",
        "demolished",
    ):
        kinds.append("Building")
    return list(dict.fromkeys(kinds))


def light_range(tags):
    return max(
        (
            number(v) or 0
            for k, v in tags.items()
            if k.startswith("seamark:light:") and k.endswith(":range")
        ),
        default=0,
    )


def colors(v):
    return [COLORS[c] for c in v.split(";") if c in COLORS]


def lights(t):
    groups = defaultdict(dict)
    for k, v in t.items():
        match = re.fullmatch(r"seamark:light:(?:(\d+):)?(\w+)", k)
        if match:
            groups[match[1] or "0"][match[2]] = v
    if not groups:
        groups["0"] = {}
    sectors = []
    for idx, l in sorted(groups.items()):
        if idx != "0":
            l = {**groups.get("0", {}), **l}
        rhythm = {}
        if l.get("character") in RHYTHM:
            rhythm["lightCharacteristic"] = RHYTHM[l["character"]]
        if number(l.get("period")) is not None:
            rhythm["signalPeriod"] = number(l["period"])
        if "group" in l:
            rhythm["signalGroup"] = [l["group"]]
        attrs = {}
        if c := colors(l.get("colour", "")):
            attrs["colour"] = c
        nm = number(l.get("range"))
        if nm is not None:
            attrs["valueOfNominalRange"] = nm
        if "sector_start" in l or "sector_end" in l:
            start, end = number(l.get("sector_start")), number(l.get("sector_end"))
            if start is not None and end is not None and max(start, end) <= 360:
                attrs["sectorLimit"] = {
                    "sectorLimitOne": {"sectorBearing": start},
                    "sectorLimitTwo": {"sectorBearing": end},
                }
            sectors.append({**rhythm, "lightSector": [attrs]})
        elif idx != "0" or len(groups) == 1:
            if rhythm:
                attrs["rhythmOfLight"] = rhythm
            if nm is not None:
                attrs["majorLight"] = nm >= 10
            yield "LightAllAround", attrs, idx
    if sectors:
        yield "LightSectored", {"sectorCharacteristics": sectors}, "sectors"


def attributes(kind, t):
    a = {}
    m = "seamark:" + t.get("seamark:type", "") + ":"
    if kind in ("Wreck", "Obstruction", "UnderwaterAwashRock"):
        level = {"submerged": 3, "covers": 4, "awash": 5, "dry": 2}.get(
            t.get(m + "water_level")
        )
        if level is not None:
            a["waterLevelEffect"] = level
        value = number(t.get(m + "depth"))
        if value is not None:
            a["valueOfSounding"] = value
    if kind == "Dolphin":
        cat = t.get("seamark:dolphin:category", t.get("seamark:mooring:category"))
        category = {
            "mooring_dolphin": 1,
            "deviation_dolphin": 2,
            "berthing_dolphin": 3,
            "fender_dolphin": 4,
        }.get(cat)
        if category:
            a["categoryOfDolphin"] = [category]
    if kind == "FerryRoute":
        category = {
            "free_moving": 1,
            "cable": 2,
            "chain": 2,
            "ice": 3,
            "high_speed": 5,
        }.get(t.get("seamark:ferry_route:category", t.get("ferry")))
        if category:
            a["categoryOfFerry"] = [category]
    if kind == "SmallCraftFacility":
        v = t.get(
            "seamark:small_craft_facility:category",
            t.get("seamark:small_craft_facility", ""),
        ).split(";")
        service = {
            "fuel": 13,
            "boatyard": 5,
            "boat_repair": 32,
            "boat_lift": 3,
            "pump_out": 26,
            "water_point": 12,
            "sanitary_dump_station": 26,
            "drinking_water": 12,
            "charging_station": 14,
        }
        codes = {CRAFT[k] for k in v if k in CRAFT}
        if t.get("crane:type") in ("ship_lift", "boat_lift", "travel_lift"):
            codes.add(3)
        for k in ["waterway", "amenity", "shop"]:
            if t.get(k) in service:
                codes.add(service[t[k]])
        if codes:
            a["categoryOfSmallCraftFacility"] = sorted(codes)
    if kind == "HarbourFacility":
        v = t.get("seamark:harbour:category", t.get("harbour", "")).split(";")
        if t.get("leisure") == "marina":
            v.append("marina")
        if t.get("amenity") == "ferry_terminal":
            v.append("ferry")
        if t.get("industrial") == "shipyard" or t.get("man_made") == "shipyard":
            v.append("shipyard")
        code = {
            "marina": 5,
            "yacht": 5,
            "fishing": 4,
            "ferry": 3,
            "shipyard": 9,
            "naval": 6,
            "container": 10,
        }
        if cats := sorted({code[k] for k in v if k in code}):
            a["categoryOfHarbourFacility"] = cats
        if "vhf" in t:
            a["communicationChannel"] = [t["vhf"]]
    if kind == "RestrictedArea":
        cat = {
            "nature_reserve": 4,
            "bird_sanctuary": 5,
            "fish_sanctuary": 22,
            "ecological_reserve": 23,
        }
        c = (
            t.get(
                "seamark:restricted_area:category",
                t.get("protection_title", t.get("leisure", "")),
            )
            .lower()
            .replace(" ", "_")
        )
        if c in cat:
            a["categoryOfRestrictedArea"] = [cat[c]]
        values = {
            n
            for key, n in [
                ("anchoring", 1),
                ("fishing", 3),
                ("entry", 7),
                ("motorboat", 42),
            ]
            if t.get(key) == "no" and key + ":conditional" not in t
        }
        codes = {
            "no_anchoring": 1,
            "no_fishing": 3,
            "no_entry": 7,
            "speed_restricted": 27,
        }
        for v in t.get("seamark:restricted_area:restriction", "").split(";"):
            if v in codes:
                values.add(codes[v])
        if "maxspeed:boat" in t:
            values.add(27)
        if values:
            a["restriction"] = sorted(values)
    if kind == "ShorelineConstruction":
        c = t.get(
            "seamark:shoreline_construction:category",
            t.get("man_made", t.get("waterway", t.get("leisure"))),
        )
        if c in SHORE:
            a["categoryOfShorelineConstruction"] = SHORE[c]
    if kind.endswith(("Beacon", "Buoy")) or kind == "Daymark":
        if c := colors(t.get(m + "colour", "")):
            a["colour"] = c
        for label, attr, vals in [
            (
                "Lateral",
                "categoryOfLateralMark",
                [
                    "port",
                    "starboard",
                    "preferred_channel_starboard",
                    "preferred_channel_port",
                ],
            ),
            ("Cardinal", "categoryOfCardinalMark", ["north", "east", "south", "west"]),
        ]:
            if label in kind and t.get(m + "category") in vals:
                a[attr] = 1 + vals.index(t[m + "category"])
        shapes = (
            [
                "conical",
                "can",
                "spherical",
                "pillar",
                "spar",
                "barrel",
                "super-buoy",
                "ice_buoy",
            ]
            if kind.endswith("Buoy")
            else ["stake", "withy", "tower", "lattice", "pile", "cairn", "buoyant"]
        )
        if t.get(m + "shape") in shapes:
            a["buoyShape" if kind.endswith("Buoy") else "beaconShape"] = (
                1 + shapes.index(t[m + "shape"])
            )
        shape = t.get("seamark:topmark:shape")
        if shape in TOP:
            a["topmark"] = {"topmarkDaymarkShape": TOP[shape]}
            if c := colors(t.get("seamark:topmark:colour", "")):
                a["topmark"]["colour"] = c
        if kind == "Daymark" and t.get("seamark:daymark:shape") in TOP:
            a["topmarkDaymarkShape"] = TOP[t["seamark:daymark:shape"]]
    if kind == "Bridge" and "bridge:movable" in t:
        a["openingBridge"] = t["bridge:movable"] != "no"
    return a


def components(t, kinds):
    for k in kinds:
        if k == "light":
            yield from lights(t)
            continue
        yield k, attributes(k, t), ""
        if k == "Bridge":
            value = number(
                t.get(
                    "seamark:bridge:clearance_height",
                    t.get("maxheight:marine", t.get("maxheight:boat")),
                )
            )
            moving = t.get("bridge:movable", "no") != "no"
            if value is not None and not moving:
                yield "SpanFixed", {
                    "verticalClearanceFixed": {"verticalClearanceValue": value}
                }, ""
            if moving:
                a = {}
                for state, attr in [
                    ("closed", "verticalClearanceClosed"),
                    ("open", "verticalClearanceOpen"),
                ]:
                    v = number(t.get("seamark:bridge:clearance_height_" + state))
                    if v is not None:
                        a[attr] = {"verticalClearanceValue": v}
                yield "SpanOpening", a, ""


# Only an exact matching language tag establishes the language of a local
# spelling. Retain all other language variants unchanged in the source section.
LANGUAGES = table(
    "en=eng it=ita fr=fra de=deu es=spa pt=por ca=cat gl=glg eu=eus "
    "nl=nld fi=fin sv=swe da=dan no=nor nb=nob nn=nno is=isl fo=fao "
    "ga=gle cy=cym gd=gla br=bre mt=mlt el=ell tr=tur hr=hrv sl=slv "
    "sr=srp bs=bos sq=sqi pl=pol lt=lit lv=lav et=est uk=ukr ru=rus "
    "ro=ron bg=bul ka=kat"
)


def chart_names(tags):
    """Local default and optional English alternate, with source keys for auditing."""
    local = next(
        (k for k in ("name", "seamark:name", "name:en") if tags.get(k, "").strip()),
        None,
    )
    if not local:
        return [], set()
    value = tags[local]
    matches = [
        k
        for k in tags
        if k.startswith("name:") and k[5:] in LANGUAGES and tags[k] == value
    ]
    keys = {local}
    language = "und"
    if len(matches) == 1:
        language = LANGUAGES[matches[0][5:]]
        keys.add(matches[0])
    names = [dict(name=value, language=language, nameUsage=1)]
    if tags.get("name:en", "").strip() and tags["name:en"] != value:
        names.append(dict(name=tags["name:en"], language="eng", nameUsage=2))
        keys.add("name:en")
    return names, keys


def scales(records, metric, cell=None):
    # Calculate on logical anchors once, independently of the destination grid.
    objects = {r["osm"]: r for r in records if r["class"] != "Building"}
    keys = sorted(objects)
    points = [metric(objects[k]["anchor"]) for k in keys]
    tree = s.STRtree(points)
    # Compete with other navigation aids, not every rock, quay and cable
    # in the harbour. Rank the whole assembly once, including attached lights.
    aids = {}
    for r in records:
        kind, key = r["class"], r["osm"]
        if kind == "MooringBuoy" or not (
            kind.endswith(("Buoy", "Beacon")) or kind.startswith("Light")
        ):
            continue
        if s.get_dimensions(r["g"]) != 0:
            continue
        priority = (
            r["tags"].get("seamark:type") == "light_major",
            light_range(r["tags"]),
            kind.startswith("Light"),
            kind.startswith(("Cardinal", "IsolatedDanger", "SafeWater")),
            key,
        )
        aids[key] = max(priority, aids.get(key, ()))
    approach = {}
    context = {}
    for i, k in enumerate(keys):
        near = tree.query(points[i], predicate="dwithin", distance=600)
        context[k] = (len(near) - 1, sum(j < i for j in near))
        if k in aids:
            higher = sum(aids.get(keys[j], ()) > aids[k] for j in near)
            if higher < 3:
                approach[k] = (12, 10, 9)[higher]
    for r in records:
        k = r["class"]
        t = r["tags"]
        n, rank = context.get(r["osm"], (0, 0))
        base = 8
        if k.endswith(("Buoy", "Beacon")) or k.startswith("Light"):
            base = 11
        if k in HAZARDS:
            base = 10
        if k in (
            "HarbourFacility",
            "Landmark",
            "Fairway",
            "FerryRoute",
            "RestrictedArea",
        ):
            base = 12
        if k.startswith(
            ("TrafficSeparation", "Separation", "DeepWater", "Recommended")
        ):
            base = 15
        nm = light_range(t)
        width = max(np.ptp(np.array(metric(r["g"]).bounds).reshape(2, 2), axis=0))
        if cell is not None:
            x, y, e, north = r["g"].bounds
            # A long object may have its anchor outside a worker's halo.
            # Compute one context-independent threshold for every such fragment.
            if x <= cell[0] or y <= cell[1] or e >= cell[2] or north >= cell[3]:
                n = rank = 0
                width = (
                    max(north - y, (e - x) * math.cos(math.radians((north + y) / 2)))
                    * 111320
                )
        index = (
            base
            + (1 if not n else -min(4, n // 8 + int(rank > 4)))
            + int(width > 600)
            + int(width > 5000)
        )
        if nm >= 10 or t.get("seamark:type") == "light_major":
            index = max(index, 15 + int(nm >= 20))
        policy = ""
        if k == "Building" and not t.get("seamark:type"):
            # Physical prominence from the whole footprint, even at a tile seam.
            index = (4, 5, 6, 8, 9, 10, 11)[
                bisect_right((6, 10, 16, 30, 65, 130), width)
            ]
            policy = ", waterfront footprint extent"
        if t.get("name") or t.get("name:en"):
            if k == "LandRegion" and t.get("place") in ("city", "town"):
                index = max(index, 14 if t["place"] == "city" else 12)
                policy = ", settlement name"
            elif k in ("LandArea", "LandRegion", "SeaAreaNamedWaterArea"):
                index = max(index, 9 + bisect_right((100, 350, 800, 1800, 5000), width))
                policy = ", geographic name"
            elif k in ("Canal", "River", "Tideway"):
                index = max(index, 7 + bisect_right((150, 400, 1000, 2500), width))
                policy = ", named waterway"
        if k == "FerryRoute":
            # Local ferry variants must recede before the primary tracks.
            index = min(index, 9 if rank < 2 else 6)
        if k == "osea:Water":
            index = min(index, 7)
        index = max(index, approach.get(r["osm"], 0))
        r["scale"] = LADDER[max(0, min(index, len(LADDER) - 1))]
        r["reason"] = (
            f"base {LADDER[base]}, neighbours {n}, rank {rank}, extent {round(width)}m, range {nm}NM{policy}"
        )
        if r["osm"] in approach:
            r["reason"] += ", approach aid"
    best = Counter()
    for r in records:
        best[r["osm"]] = max(best[r["osm"]], r["scale"])
    for r in records:
        r["scale"] = best[r["osm"]]
        r["attrs"]["scaleMinimum"] = r["scale"]


BINDINGS = config("bindings")


def validate(kind, attrs, report):
    """Do not infer mandatory equipment properties from buoyage conventions."""
    if kind.startswith("osea:"):
        return
    schema = BINDINGS[kind]
    for name in list(attrs):
        if name not in schema:
            report["excluded"]["unsupported-binding/" + kind + "/" + name] += 1
            del attrs[name]
            continue
        lo, hi, allowed = schema[name]
        value = attrs[name]
        values = value if isinstance(value, list) else [value]
        valid = []
        for v in values:
            if isinstance(v, dict):
                validate(name, v, report)
            if v is not None and allowed and v not in allowed:
                report["unknown"][kind + "/" + name + "=" + str(v)] += 1
            else:
                valid.append(v)
        if not valid:
            del attrs[name]
        elif hi == 1:
            attrs[name] = valid[0]
        else:
            attrs[name] = valid
    for name, (lo, hi, allowed) in schema.items():
        if lo and name not in attrs:
            report["missingMandatory"][kind + "/" + name] += 1
            attrs.setdefault("osea:incomplete", []).append(name)
