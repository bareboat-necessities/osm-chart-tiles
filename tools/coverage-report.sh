#!/usr/bin/env bash
# Deterministic validation evidence from a verified public v4 catalog.
set -euo pipefail
jq '
  . as $c |
  {catalogGeneration:.generation,sourceCatalogSHA256:.sourceCatalogSHA256,
   publicBounds,progress:(.progress//null),physicalTiles:(.tiles|length),
   logicalTiles:([.tiles[].features|length]|add),
   packs:(.assets|length),downloadBytes:([.assets[].bytes]|add),
   byBand:([range(1;7) as $b |
     [ $c.tiles[] | (.id[1:2]|tonumber) as $base |
       select($base<=$b and $b<$base+(.features|length)) |
       {count:.features[$b-$base],bytes:.length,sourceCells} ] as $t |
     {band:$b,logicalTiles:($t|length),featureFragments:([$t[].count]|add//0),
      referencedBytes:([$t[].bytes]|add//0)}]),
   coverage:{sourceCells:.sourceCellCount,
      surfaceOnly:([.coverageEvidence[]|select(.thematic=="surface-only")]|length),
      community:([.coverageEvidence[]|select(.thematic=="community")]|length),
      perCellEvidence:([.coverageEvidence[]|select(has("missingReferences"))]|length),
      missingReferences:([.coverageEvidence[].missingReferences|numbers]|add//0),
      sourceIngestionRejections:([(.sourceInventory//{})[] | (.rejected//{}) |
                                 to_entries[] | .value | numbers]|add//0)},
   sourceDates:([(.sourceInventory//{})[].date|strings]|unique)}
' "$1"
