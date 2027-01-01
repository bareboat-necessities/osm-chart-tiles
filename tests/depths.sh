#!/usr/bin/env bash
# Copyright (c) 2026 Mikhail Grushinskiy
# Release a catalog with surveys, models and shared depth files, in the order
# of the European job.
source tests/common.sh
charts=$5 depths=$6 models=$7
setup '[4.01,52.01,4.49,52.24]' 3 51 4.2 53
echo '{}' > "$OSEA_CONFIG/geography.json"
window harbour harbour capital passage
"$exe" pack "$out" "$root/work" test
"$exe" bands "$root/work" "$root" "$root/result"
index=$root/result/catalog.json
# Lend the slices of two charts to the survey cells and two modeled cells.
python3 - "$index" <<'PY'
import hashlib, json, pathlib, sys
index = pathlib.Path(sys.argv[1])
catalog = json.loads(index.read_text())
def lend(band, step, cells):
    row = next(t for t in catalog["tiles"] if t["id"].startswith(f"b{band}_"))
    asset = catalog["assets"][row["pack"]]
    data = (index.parent/row["pack"]).read_bytes()[row["offset"]:][:row["length"]]*len(cells)
    sha = hashlib.sha256(data).hexdigest()
    name = sha+".pack"
    (index.parent/name).write_bytes(data)
    catalog["assets"][name] = dict(asset, sha256=sha, bytes=len(data), url=asset["url"].replace(row["pack"], name))
    for i, (x, y) in enumerate(cells):
        catalog["tiles"].append(dict(row, id=f"b{band}_{round(x*1e7)}_{round(y*1e7)}.osea", pack=name,
            offset=i*row["length"], display=[x, y, x+step, y+step]))
lend(3, 1.25, [(7.5, 53.75), (7.5, 55)])
lend(4, .25, [(7.5, 54), (7.75, 54), (7.75, 55), (8, 55)])
del catalog["generation"]
text = json.dumps(catalog, sort_keys=True, separators=(",", ":"), ensure_ascii=False)
catalog["generation"] = hashlib.sha256((text+"\n").encode()).hexdigest()
index.write_text(json.dumps(catalog, sort_keys=True, separators=(",", ":"), ensure_ascii=False)+"\n")
PY
# The number of processes must not change the depths. A failed one leaves the
# catalog as it was.
python3 - "$root" <<'PY'
import json, math, pathlib, sys
root = pathlib.Path(sys.argv[1])
rows = "\n".join(" ".join(str(-round(60+55*math.sin(x/9)*math.cos(y/7), 1)) for x in range(420)) for y in range(420))
(root/"model.asc").write_text(f"ncols 420\nnrows 420\nxllcorner 3\nyllcorner 50\ncellsize {1/60!r}\nNODATA_value -32767\n{rows}\n")
(root/"model.prj").write_text('GEOGCS["WGS 84",DATUM["WGS_1984",SPHEROID["WGS 84",6378137,298.257223563]],PRIMEM["Greenwich",0],UNIT["degree",0.0174532925199433]]')
sources = [dict(s, processingSha256="a"*64) for s in json.load(open("config/bathymetry.json"))
           if s["dataset"] in ("gebco-2026-europe", "de-bsh-north-50m")]
for workers in (1, 5):
    for name, path in (("model", "model.asc"), ("absent", "absent.asc")):
        (root/f"{name}-{workers}").write_text(json.dumps(dict(areas=True, contours=True, rebuild=[], refresh=False,
            cache=str(root/f"blocks-{workers}"), workers=workers, sources=[dict(path=str(root/path), metadata=s) for s in sources])))
PY
for workers in 1 5; do
    cp -r "$root/result" "$root/models-$workers"
    reject "$models" "$root/models-$workers/catalog.json" < "$root/absent-$workers"
    cmp "$index" "$root/models-$workers/catalog.json"
    "$models" "$root/models-$workers/catalog.json" < "$root/model-$workers" > "$root/counts-$workers"
done
expect '.tiles>3 and .areas>0 and .contours>0' "$root/counts-1"
cmp "$root/counts-1" "$root/counts-5"
diff -r "$root/models-1" "$root/models-5"
"$depths" "$index" tests/fixtures/he622-headers.json config/bathymetry.json
source tools/release.sh
source tests/mock-releases.sh
chart_product
python3 tools/check-depth.py europe "$index" --files
public_assets "$index"
python3 tools/depth-sizes.py "$index" > "$root/sizes"
for source in PANGAEA.972152 PANGAEA.972153 gebco-2026-europe de-bsh-north-50m; do grep -q " $source " "$root/sizes"; done
total=$(client_bytes "$index" "$root/result")
sealed=$root/result/charts.json.zst
[[ $total == $(( $(stat -c%s "$sealed") + $(cat "$root/result"/*.{pack,names,waterways,depth} | wc -c) - $(cat "$root/result"/*.depth.pack | wc -c) )) ]]
echo '{"208":[[16,17]]}' > "$OSEA_CONFIG/coverage.json"
bash tools/coverage-report.sh "$index" | python3 tools/depth-report.py europe "$index" | jq -e '.bathymetry' >/dev/null
compare_bands "$root/absent" "$index"
# Every companion is one range of a shared file and names its sources.
"$charts" "$sealed" --catalog-only
zstd -dcq "$sealed" | jq -e --slurpfile full "$index" '
    . as $c | ([.tiles[]|select(.depth)]|length)==([$full[0].tiles[]|select(.depth)]|length) and
    (.hydrography|keys)==["PANGAEA.972152","PANGAEA.972153","de-bsh-north-50m","gebco-2026-europe"] and
    .hydrography==$full[0].hydrography and
    any(.tiles[];.depth.sources==["de-bsh-north-50m","gebco-2026-europe"]) and
    all(.tiles[]|select(.depth); $c.assets[.depth.pack].kind=="depth" and
        .depth.offset+.depth.bytes<=$c.assets[.depth.pack].bytes)' >/dev/null
open_release "$catalog_tag" create
publication_baseline "$root/work/catalog.json"
publish_snapshot "$root/result"
# Clients fetch the shared files. The build record keeps one for each chart.
[[ $(grep -c '\.depth$' "$root/uploads") == $(zstd -dcq "$sealed" | jq '[.assets[]|select(.kind=="depth")]|length') ]]
[[ $(tail -2 "$root/uploads" | paste -sd' ') == "$catalog_tag/catalog.json $catalog_tag/charts.json.zst" ]]
rm "$root/uploads"
publication_baseline "$root/work/catalog.json"
publish_snapshot "$root/result"
[[ ! -e $root/uploads ]]
