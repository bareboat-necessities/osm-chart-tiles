"""Draw fixed-camera SCAMIN comparisons using only the installed reader and Pillow."""

import subprocess, json, sys, math
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

W, H = 520, 317
land = "#ede6cd"
water = "#b9e3ec"
ink = "#132f43"


def font(n, bold=False):
    return ImageFont.truetype("DejaVuSans" + ("-Bold" if bold else "") + ".ttf", n)


def pane(reader, catalog, bounds, scale):
    x, y, u, v = bounds
    mx = (x + u) / 2
    my = (y + v) / 2
    cos = math.cos(math.radians(my))
    fac = max(W / ((u - x) * cos), H / (v - y))

    def pixel(a, b):
        return (
            int(W / 2 + (a / 1e7 - mx) * cos * fac),
            int(H / 2 - (b / 1e7 - my) * fac),
        )

    def path(p):
        return [pixel(a, b) for a, b in zip(p[1::2], p[2::2])]

    read = subprocess.run(
        [
            reader,
            catalog,
            "--scale",
            str(scale),
            "--bounds",
            *map(str, bounds),
            "--dump",
        ],
        capture_output=True,
        check=True,
    )
    rows = [json.loads(line) for line in read.stdout.splitlines()]
    im = Image.new("RGB", (W, H), water)
    draw = ImageDraw.Draw(im)
    if not any(r["attributes"].get("osea:reducePattern") for r in rows):
        for i in range(8, W, 18):
            for j in range(8, H, 18):
                draw.point((i, j), fill="#6daabc")

    def area(r, color):
        mask = Image.new("L", (W, H))
        brush = ImageDraw.Draw(mask)
        for p in r["paths"]:
            if p[0] in (2, 3):
                brush.polygon(path(p), fill=255 if p[0] == 2 else 0)
        im.paste(color, (0, 0, W, H), mask)

    for r in rows:
        if r["type"] == "LandArea" and not r["origin"]:
            area(r, land)
            for e in r.get("edges", []):
                draw.line(path(e), "#436e75", 1)
    for r in rows:
        if not r["origin"]:
            continue
        k = r["type"]
        if k in ("Building", "ShorelineConstruction", "Pontoon"):
            area(r, "#bdb69d" if k == "Building" else "#71818a")
        if k in ("LandArea", "osea:Water"):
            continue
        color = (
            "#d05c72"
            if k in ("RestrictedArea", "FerryRoute")
            else "#1a817f" if k in ("Fairway", "HarbourFacility") else "#586975"
        )
        for p in r["paths"] + r.get("edges", []):
            if p[0] == 1:
                draw.line(path(p), color, 1)
    count = 0
    for r in rows:
        if not r["owner"] or r["paths"][0][0] != 0:
            continue
        px, py = pixel(*r["anchor"])
        if not (0 <= px < W and 0 <= py < H):
            continue
        k = r["type"]
        count += 1
        color = (
            "#ec7934"
            if k.startswith("Light")
            else "#b33b5b" if k.endswith(("Beacon", "Buoy")) else "#174b5b"
        )
        draw.ellipse((px - 3, py - 3, px + 3, py + 3), color, outline="white")
    return im, count


def render(reader, catalog, out):
    c = json.loads(catalog.read_text())
    names = {
        "helsinki": "Helsinki · Suomenlinna",
        "stockholm": "Stockholm",
        "amsterdam": "IJmuiden · Amsterdam",
        "malchow": "Malchow",
        "mirow": "Mirow",
        "warnemuende": "Warnemünde",
        "venice": "Venice Lagoon",
        "monaco": "Port Hercule · Monaco",
        "bergen": "Bergen",
        "offshore": "Norwegian Sea",
    }
    cameras = c["sources"]
    if "coastalPolicy" in c:
        from sources import config
        from spatial import box

        cameras = {
            k: region
            for k, region in config("europe-v1")["regions"].items()
            if any(
                box(*t["bounds"]).intersects(box(*region["view"])) for t in c["tiles"]
            )
        }
        if not cameras:
            cameras = {"pilot": {"view": c["tiles"][0]["bounds"]}}
            names["pilot"] = c["pilot"] or "Coastal sample"
    locations = [n for n in names if n in cameras]
    img = Image.new("RGB", (3 * W + 88, len(locations) * (H + 58) + 162), "#f6f8f7")
    d = ImageDraw.Draw(img)
    d.text((24, 14), "European waters    /    Scale comparison", ink, font(32, True))
    d.text(
        (26, 58),
        "Fixed view per row    •    Counts show visible point anchors    •    Community preview only",
        ink,
        font(17),
    )
    for i, scale in enumerate((6000, 25000, 150000)):
        left = 24 + (W + 20) * i
        d.text((left, 98), f"1 : {scale:,}", ink, font(22, True))
        for j, n in enumerate(locations):
            top = 142 + j * (H + 58)
            im, count = pane(reader, catalog, cameras[n]["view"], scale)
            img.paste(im, (left, top))
            d.text((left, top + H + 6), names[n], ink, font(17, True))
            d.text(
                (left + W, top + H + 6),
                f"{count} points",
                "#376d75",
                font(17),
                anchor="ra",
            )
    d.text(
        (24, img.height - 30),
        "© OpenStreetMap contributors · ODbL 1.0    /    OpenSeaMap    /    OSMSHP 2024.4    /    NOAA NCEI ETOPO 2022    •    Not for navigation",
        ink,
        font(15),
    )
    img.save(out)


if __name__ == "__main__":
    render(sys.argv[1], Path(sys.argv[2]), Path(sys.argv[3]))
