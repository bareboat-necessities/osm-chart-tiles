#!/usr/bin/env bash
# Copyright (c) 2026 Mikhail Grushinskiy
# Deterministic validation evidence from a verified public catalog.
set -euo pipefail
grid=${OSEA_CONFIG:-config}/coverage.json
mask=${OSEA_CONFIG:-config}/detail-exclusions.json
jq --arg maskHash "$(sha256sum -- "$mask" | cut -d' ' -f1)" --slurpfile grid "$grid" --slurpfile mask "$mask" '
  def xy:
    capture("^(?<x>-?[0-9]+)_(?<y>-?[0-9]+)[.]osea$") |
    [(.x|tonumber),(.y|tonumber)];
  def id($x;$y): "\($x)_\($y).osea";
  if .coveragePolicy!=3 or .detailExclusionsSha256!=$maskHash then
    error("Coverage policy or detail mask does not match this catalog")
  else . end |
  . as $c |
  ([$mask[0][][]|id(.[0]*2500000;.[1]*2500000)]|INDEX(.)) as $cuts |
  ($grid[0]|to_entries|[.[]|(.key|tonumber) as $y|.value[]|
    range(.[0];.[1]+1) as $x|id($x*2500000;$y*2500000)|select($cuts[.]==null)]) as $expected |
  [ $expected[] | select($c.coverageEvidence[.] == null) ] as $missing |
  [ $c.coverageEvidence|to_entries[]|select(.value.thematic=="surface-only") |
    .key as $key | ($key|xy) as [$x,$y] |
    [id($x-2500000;$y),id($x+2500000;$y),id($x;$y-2500000),id($x;$y+2500000)] |
    map(select($c.coverageEvidence[.].thematic=="community")) |
    select(length>=3) | $key ] as $isolated |
  {catalogGeneration:.generation,sourceCatalogSHA256:.sourceCatalogSHA256,
   publicBounds,progress:(.progress//null),physicalTiles:(.tiles|length),
   logicalTiles:([.tiles[].features|length]|add),
   packs:([.assets[].band|values]|length),indexes:([.assets[].kind|values]|length),downloadBytes:([.assets[].bytes]|add),
   byBand:([range(1;($c.bands|length)+1) as $b |
     [ $c.tiles[] | (.id[1:2]|tonumber) as $base |
       select($base<=$b and $b<$base+(.features|length)) |
       {count:.features[$b-$base],bytes:.length,sourceCells} ] as $t |
     {band:$b,logicalTiles:($t|length),featureFragments:([$t[].count]|add//0),
      referencedBytes:([$t[].bytes]|add//0)}]),
   coverage:{detailExclusionsSha256:$maskHash,sourceCells:.sourceCellCount,
      expectedCells:($expected|length),missingExpectedCells:($missing|length),
      missingExpectedSample:($missing[:20]),
      surfaceOnlyWithThreeCommunityNeighbours:($isolated|length),
      isolatedSurfaceSample:($isolated[:20]),
      surfaceOnly:([.coverageEvidence[]|select(.thematic=="surface-only")]|length),
      community:([.coverageEvidence[]|select(.thematic=="community")]|length),
      perCellEvidence:([.coverageEvidence[]|select(has("missingReferences"))]|length),
      missingReferences:([.coverageEvidence[].missingReferences|numbers]|add//0),
      revisionConflicts:([.coverageEvidence[]|.overlap.revisionConflicts|numbers]|add//0),
      geometryConflicts:([.coverageEvidence[]|.overlap.geometryConflicts|numbers]|add//0),
      sourceIngestionRejections:([(.sourceInventory//{})[] | (.rejected//{}) |
                                 to_entries[] | .value | numbers]|add//0)},
   sourceDates:([(.sourceInventory//{})[].date|strings]|unique)}
' "$1"
