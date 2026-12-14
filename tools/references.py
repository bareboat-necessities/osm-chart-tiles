"""Extract supporting geometry for existing regional relations from a larger sorted PBF."""

import osmium
from model import classify


def collect(primary, regional, output):
    ids = set()
    for f in primary:
        for rel in osmium.FileProcessor(f, osmium.osm.RELATION):
            if classify(dict(rel.tags)):
                ids.add(rel.id)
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
