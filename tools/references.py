"""Extract supporting geometry for existing regional relations from a larger sorted PBF."""

import osmium
import os, subprocess, json


def collect(primary, regional, output):
    records = []
    for f in primary:
        for rel in osmium.FileProcessor(f, osmium.osm.RELATION):
            records.append((rel.id, json.dumps(dict(rel.tags))))
            if len(records) > 100000:
                raise ValueError("subdivide region before reference expansion")
    exe = os.environ.get("OSEA_TRANSLATE", "osea-translate")
    result = subprocess.run(
        [exe, "classify"],
        input="".join(tags + "\n" for _, tags in records),
        text=True,
        check=True,
        capture_output=True,
    )
    ids = {
        item[0]
        for item, row in zip(records, result.stdout.splitlines(), strict=True)
        if json.loads(row)
    }
    if len(ids) > 50000:
        raise ValueError("subdivide region before reference expansion")
    # Native ID filtering and disk-backed reference writer avoid importing a city
    # into SQLite. Preserve nested relation types for the multipolygon resolver.
    matched = 0
    with osmium.BackReferenceWriter(
        output, regional, relation_depth=4, remove_tags=False, overwrite=True
    ) as sink:
        if ids:
            stream = osmium.FileProcessor(regional, osmium.osm.RELATION)
            for obj in stream.with_filter(osmium.filter.IdFilter(ids)):
                matched += 1
                sink.add(obj)
    with osmium.io.Reader(str(regional)) as reader:
        date = reader.header().get("osmosis_replication_timestamp")
    return dict(seedRelations=len(ids), matchedRelations=matched, sourceDate=date)
