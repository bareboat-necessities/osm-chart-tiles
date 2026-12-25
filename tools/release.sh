#!/usr/bin/env bash
# Single trusted writer. Only the catalog pointer is mutable.
set -euo pipefail
repo=bareboat-necessities/osm-chart-tiles
market=${OSEA_MARKET:-europe}
case "$market" in
    europe) label=European; envelope='[-45,15,75,75]'; baseline_grid='[-30,30,60,75]' ;;
    australia) label=Australian; envelope='[90,-60,180,0]'; baseline_grid=$envelope ;;
    japan) label=Japanese; envelope='[120,15,165,60]'; baseline_grid=$envelope ;;
    *) echo "Unknown OSEA market" >&2; exit 1 ;;
esac
build_tag=tiles-$market-build-v6
public_tag=tiles-$market-catalog-v7
catalog_tag=$build_tag
validate_index=validate
chart_product() {
    catalog_tag=$public_tag
    validate_index=validate-bands
    OSEA_INSPECT=${OSEA_INSPECT:-./build/osea-inspect}
}
exe=${OSEA_TRANSLATE:-./osea-translate}
source tools/sources.sh
api() { gh api "repos/$repo/$1" "${@:2}"; }
# All workflows of this repository share one hourly allowance of API requests,
# and every uploaded file uses one. Prints the requests left, the reset time
# and the allowance. Reading them is free.
quota() { gh api rate_limit --jq '.resources.core|"\(.remaining) \(.reset) \(.limit)"' 2>/dev/null || true; }
# Pause while fewer than $1 requests are left, then carry on after the reset.
# If the allowance cannot be read, go ahead and let the request itself decide.
await_quota() {
    local left reset pause
    for _ in {1..6}; do
        read -r left reset _ < <(quota) || return 0
        [[ $left =~ ^[0-9]+$ && $reset =~ ^[0-9]+$ ]] || return 0
        (( left < $1 )) || return 0
        pause=$((reset - $(date +%s) + 5))
        if (( pause < 5 )); then pause=5; elif (( pause > 3605 )); then pause=3605; fi
        echo "$left GitHub API requests left. Waiting $pause s for the hourly reset" >&2
        sleep "$pause"
    done
}
# Requests to keep free before a batch of uploads. The three markets can
# publish at the same time, and each batch holds up to 32 files.
upload_reserve=150
retry() {
    local pause
    for pause in 2 6 12 0; do
        if "$@" > "$state/retry.tmp"; then cat "$state/retry.tmp"; return 0; fi
        await_quota 1
        sleep "$pause"
    done
    return 1
}
# Only the coordinator writes. Cache each paginated inventory independently
# and refresh just the tags changed by a batch.
inventory() {
    local tag=$1 id
    id=$(<"$state/ids/$tag")
    if ! retry api "releases/$id/assets?per_page=100" --paginate --slurp |
        jq -e 'add | map({key:.name,value:{id,size,digest,state}}) | from_entries' > "$state/assets.tmp"; then
        echo "Could not read release inventory for $tag ($id)" >&2
        return 1
    fi
    mv "$state/assets.tmp" "$state/assets/$tag"
}
release_notes() {
    local notices
    notices=$(cat "$(dirname "${BASH_SOURCE[0]}")/../OSEA-NOTICES.md") || return 1
    [[ $notices == *"Not for navigation"* && $notices == *"PANGAEA.972153"* &&
       $notices == *"opendatacommons.org/licenses/odbl/1-0/"* ]] || return 1
    printf 'See the [regional catalog](https://github.com/%s/releases/tag/%s) for coverage and source dates.\n\n%s\n' "$repo" "$public_tag" "$notices"
}
open_release() {
    local tag=$1 mode=$2 title id notes
    mkdir -p "$state/ids" "$state/assets"
    [[ ! -f $state/assets/$tag ]] || return 0
    if ! id=$(api "releases/tags/$tag" --jq .id); then
        [[ $mode == create ]] || return 1
        case $tag in
            "$public_tag") title="$label chart catalog" ;;
            "$build_tag") title='Build inputs · European source index and preservation reports' ;;
            "tiles-$market-v7-"*) title="$label scale bands · ${tag#tiles-$market-v7-} · 15° square from southwest corner" ;;
            "$build_tag"-[ew]*) title="Build inputs · 15° longitude strip from ${tag#"$build_tag"-}" ;;
            *) return 1 ;;
        esac
        notes=$(release_notes) || return 1
        id=$(api releases -X POST -f tag_name="$tag" -f name="$title" -f target_commitish="$GITHUB_SHA" \
            -F prerelease=true -f make_latest=false --jq .id \
            -f body="$notes")
    fi
    [[ $id =~ ^[0-9]+$ ]]
    echo "$id" > "$state/ids/$tag"
    inventory "$tag"
}
matches() {
    jq -e --arg name "$2" --arg sha "$3" '.[$name]|.state=="uploaded" and .digest==("sha256:"+$sha)' "$state/assets/$1" >/dev/null
}
download_asset() {
    local tag=$1 key=$2 path=$3 id
    id=$(jq -er --arg n "$key" '.[$n].id' "$state/assets/$tag") || return 1
    api "releases/assets/$id" -H 'Accept: application/octet-stream' > "$path.part" || return 1
    matches "$tag" "$key" "$(hash_file "$path.part")" || return 1
    mv "$path.part" "$path"
}
# validate pins every URL to this repository and the expected region
# or source index before any tag or filename is used in a path or API call.
references() {
    "$exe" "$validate_index" "$1" || return 1
    if [[ $catalog_tag == "$public_tag" ]]; then public_assets "$1" || return 1; fi
    catalog_references "$@"
}
# Name every file of a sealed catalog by release tag and address. This reads
# the catalog without the native tools.
inventory_of() {
    zstd -dcq -- "$1" | jq -e --arg market "$market" --arg base "https://github.com/$repo/releases/download/" '
        def need(ok; why): if ok then . else error(why) end;
        need(.format==7 and .schema==7 and .releases.charts == $base+"tiles-"+$market+"-v7-"; "Unexpected sealed catalog") |
        .releases.charts as $charts |
        {generation, releases: ([.assets | to_entries[] |
            need((.value.square | type=="string" and test("^[ns][0-9]+-[ew][0-9]+$")) and
                 (.value.sha256 | type=="string" and test("^[a-f0-9]{64}$")) and
                 .key[:65] == .value.sha256+"." and (.key[65:] | test("^[a-z0-9.]+$"));
                 "Unexpected file in the sealed catalog")] | group_by(.value.square) |
            map({key:("tiles-"+$market+"-v7-"+.[0].value.square),
                 value:(map(.key as $name | {key, value:{url:($charts+.value.square+"/"+$name), sha256:.value.sha256, bytes:.value.bytes}}) | from_entries)}) |
            from_entries)}'
}
catalog_references() {
    local file=$1 sealed=${2:-} sha
    if [[ -n $sealed ]]; then
        # Clients read the sealed catalog. Its inventory also names the files
        # that only sealing creates. The build record stays beside it.
        inventory_of "$sealed" > "$state/sealed.json" || return 1
        jq -e --slurpfile sealed "$state/sealed.json" '.generation==$sealed[0].generation' "$file" >/dev/null ||
            { echo "The sealed catalog belongs to another build" >&2; return 1; }
        jq --arg catalog "$catalog_tag" --arg record "$(hash_file "$file")" --arg client "$(hash_file "$sealed")" \
            --argjson recordBytes "$(stat -c%s "$file")" --argjson clientBytes "$(stat -c%s "$sealed")" '
            .releases | map_values(map_values({sha256,bytes})) |
            .[$catalog] = {($record+".catalog.json"):{sha256:$record,bytes:$recordBytes},
                           ($client+".charts.json.zst"):{sha256:$client,bytes:$clientBytes}}' "$state/sealed.json"
        return
    fi
    sha=$(hash_file "$file")
    jq --arg catalog "$catalog_tag" --arg sha "$sha" --argjson bytes "$(stat -c%s "$file")" '
        reduce (.assets | to_entries[]) as $a
          ({($catalog):{($sha+".catalog.json"):{sha256:$sha,bytes:$bytes}}};
           .[$a.value.url | split("/")[-2]][$a.key] = ($a.value | {sha256,bytes}))' "$file"
}
missing() {
    jq -r --arg tag "$1" --slurpfile remote "$state/assets/$1" '
        .[$tag]|to_entries[] | . as $a | $remote[0][.key] |
        select(.state!="uploaded" or .digest!=("sha256:"+$a.value.sha256) or .size!=$a.value.bytes) |
        $a.key' "$2"
}
verify_inventory() {
    local refs=$1 tag
    while read -r tag; do
        open_release "$tag" read || return 1
        missing "$tag" "$refs" > "$state/missing" || return 1
        if [[ -s $state/missing ]]; then
            echo "Unverified release assets in $tag" >&2
            cat "$state/missing" >&2
            return 1
        fi
    done < <(jq -r 'keys[]' "$refs")
}
# A rebuild can recover a large number of cells while still missing whole
# regions. Check identities against the public catalog before fetching packs.
check_coverage() {
    jq -e --slurpfile public "$1" '
        .tiles | INDEX(.id) as $input |
        $public[0] | .sourceRegions as $regions |
        if ($regions|type)!="object" or ($regions|length)!=.sourceCellCount then
            error("Missing published cell inventory")
        else
            [$regions|keys[]|select($input[.]==null)] as $missing |
            if ($missing|length)>0 then
                error("Keeping the live catalog. Missing \($missing|length) published cells including \($missing[0])")
            else true end
        end' "$2" >/dev/null
}
# A physical detail tile carries two logical views. Derive the
# expected Coastal parents independently from the working cell IDs.
check_bands() {
    jq -e --argjson envelope "$envelope" --argjson baseline "$baseline_grid" --arg maskHash "$(hash_file "$config/detail-exclusions.json")" \
        --slurpfile prior "$1" --slurpfile mask "$config/detail-exclusions.json" '
        ([$mask[0][][] | "\(.[0]*2500000)_\(.[1]*2500000).osea"] | INDEX(.)) as $cuts |
        def xy:
            capture("^(b[1-4]_)?(?<x>-?[0-9]+)_(?<y>-?[0-9]+)[.]osea$") |
            [(.x|tonumber),(.y|tonumber)];
        def inside:
            xy as [$x,$y] |
            $x >= $envelope[0]*10000000 and $x < $envelope[2]*10000000 and
            $y >= $envelope[1]*10000000 and $y < $envelope[3]*10000000;
        def coastal:
            xy | map((. / 12500000 | floor) * 12500000) | "b3_\(.[0])_\(.[1]).osea";
        def region:
            xy | map((. / 150000000 | floor) * 150000000);
        def count: type=="number" and .>=0 and .==floor;
        # The first passage-policy refresh may add visible rows and light
        # reach, but may never shrink a view or change its omitted context.
        def extends($old):
            (.features|length)==($old.features|length) and
            .features as $counts |
            all($counts|keys[]; $counts[.] >= $old.features[.]) and
            .display[0] <= $old.display[0] and .display[1] <= $old.display[1] and
            .display[2] >= $old.display[2] and .display[3] >= $old.display[3];
        # A shoreline-only rebuild may repack B1–B3, but cannot change
        # their coverage, depth attachments, counts or any detailed chart.
        def fixed_part:
            del(.generation,.broadSurface) |
            .assets |= with_entries(select(.value.band==4)) |
            (.tiles[] | select(.id|test("^b[123]_"))) |= del(.pack,.offset,.length,.sha256);
        def finer_shore:
            $prior[0].broadSurface.levels[0] as $removed |
            ($prior[0].basemap.levels|has($removed)) and
            (.basemap.levels|keys)==["full","high","low","medium"] and
            $prior[0].broadSurface == {source:"OSMSHP",levels:[$removed,"low","medium"],
                toleranceDegrees:[0.006,0.0015,0.00045],regionalWaterCorrections:true} and
            .broadSurface == {source:"OSMSHP",levels:["low","medium","high"],
                toleranceDegrees:[0.0015,0.00045,0.0001125],waterToleranceDegrees:[0.006,0.0015,0.00045],
                regionalWaterCorrections:true} and
            .generation != $prior[0].generation and
            (fixed_part == ($prior[0] | del(.basemap.levels[$removed]) | fixed_part));
        . as $next | .tiles | INDEX(.id) as $rows |
        ([range($baseline[0];$baseline[2];15) as $x | range($baseline[1];$baseline[3];15) as $y |
           [$x*10000000,$y*10000000]] + [$next.sourceRegions|keys[]|region] | unique) as $regions |
        ([$regions[] | "b1_\(.[0])_\(.[1]).osea"]|sort) as $overview |
        ([$regions[] | . as [$x,$y] |
           range($x;$x+150000000;50000000) as $a |
           range($y;$y+150000000;50000000) as $b |
           "b2_\($a)_\($b).osea"]|sort) as $general |
        ($prior[0].sourceCatalogSHA256 == $next.sourceCatalogSHA256 and $prior[0].publicBounds == $next.publicBounds and $prior[0].coveragePolicy == $next.coveragePolicy) as $sameInput |
        ($sameInput and $prior[0].detailExclusionsSha256 != $next.detailExclusionsSha256) as $repack |
        ($sameInput and ($repack|not)) as $same |
        ([$next.sourceRegions|keys[]|coastal]|unique|INDEX(.)) as $parents |
        (($sameInput|not) or $next.broadSurface==$prior[0].broadSurface or ($next|finer_shore)) and
        ([$next.bands[].name]==["Overview","General","Coastal","Approach","Harbor"]) and
        ([$next.bands[].above]==[2000000,700000,200000,65000,0]) and
        ($next.localEvaluation != true) and $next.format==7 and $next.schema==7 and $next.passagePolicy==2 and
        $next.publicBounds == $envelope and $next.frontagePolicy == 2 and
        ($rows|length)==($next.tiles|length) and
        all($next.tiles[]; (.id | inside) and
            (.features|type=="array" and all(.[];count)) and
            (if (.id|startswith("b4_")) then
                (.features|length==2) and (.features==(.features|sort)) and
                ((.omittedContext//0)|count)
             else (.features|length)==1 and (has("omittedContext")|not) end)) and
        ($next.sourceRegions | type) == "object" and
        ($next.sourceRegions | length) == $next.sourceCellCount and
        # A coverage-only repack preserves retained slices. A passage
        # refresh changes them, so require separate publications.
        $next.coveragePolicy==3 and $next.detailExclusionsSha256==$maskHash and
        ($prior[0].coveragePolicy//0) <= $next.coveragePolicy and
        ($prior[0].coveragePolicy!=1 or $prior[0].passagePolicy==$next.passagePolicy) and
        all($next.sourceRegions|keys[]; $cuts[.]==null) and
        ($next.coverageEvidence|keys)==($next.sourceRegions|keys) and
        all($next.coverageEvidence[]; (.sourceFeatures|count) and
            (.thematic == (if .sourceFeatures==0 then "surface-only" else "community" end))) and
        all($next.sourceRegions | keys[]; $rows["b4_"+.] != null and $rows[coastal] != null) and
        ([$next.tiles[]|select(.id|startswith("b4_"))]|length)==$next.sourceCellCount and
        ([$next.assets[].band|values] | unique) == [1,2,3,4] and
        ([$next.tiles[]|select(.id|startswith("b1_"))|.id]|sort)==$overview and
        ([$next.tiles[]|select(.id|startswith("b2_"))|.id]|sort)==$general and
        ([$next.tiles[]|select(.id|startswith("b3_"))|.id]|sort)==($parents|keys) and
        (($same|not) or ($next.tiles|length)==($prior[0].tiles|length)) and
        all($prior[0].sourceRegions|keys[];
            $cuts[.]!=null or ($rows[coastal]!=null and $rows["b4_"+.]!=null)) and
        all($prior[0].tiles[]; . as $old | $rows[$old.id] as $row |
            ($old.id | startswith("b4_") and $cuts[.[3:]]!=null) or
            ($old.id | startswith("b3_") and $parents[.]==null) or
            ($row != null and (if $repack or ($prior[0].coveragePolicy==1 and
               $prior[0].sourceCatalogSHA256==$next.sourceCatalogSHA256) then
               $row.sha256==$old.sha256 else true end) and
             ((($sameInput or ($prior[0].coveragePolicy==2 and
                $prior[0].sourceCatalogSHA256==$next.sourceCatalogSHA256))|not) or
             ($row.omittedContext==$old.omittedContext and
              (if ($prior[0]|has("passagePolicy")|not) then ($row|extends($old))
               elif $prior[0].bands!=$next.bands and ($old.id|startswith("b4_")) then
                   $row.display==$old.display and $row.features==[$old.features[0],$old.features[-1]]
               else $row.display==$old.display and $row.features==$old.features and
                   ($prior[0].bands==$next.bands or $row.sha256==$old.sha256) end)))))
    ' "$2" >/dev/null
}
# Inclusive runs of quarter-degree columns keyed by quarter-degree row.
# The coordinator and publisher must agree before the first v7 release.
frozen_coverage() {
    jq -e 'to_entries | [ .[] | (.key|tonumber) as $y | .value[] |
         range(.[0];.[1]+1) as $x | "\($x*2500000)_\($y*2500000).osea" ] |
         select(length>0) | {sourceCellCount:length,sourceRegions:INDEX(.),tiles:[]}' \
        "$config/coverage.json"
}
# PRs cannot publish new source cells. Validate all expected cells present
# in the immutable working snapshot, without changing the production floor.
# The caller also checks the previous public catalog independently.
preview_coverage() {
    jq -e --slurpfile working "$2" '
        ($working[0].tiles|INDEX(.id)) as $live |
        .sourceRegions |= with_entries(select($live[.key] != null)) |
        .sourceCellCount = (.sourceRegions|length) |
        select(.sourceCellCount>0)' "$1"
}
# The receipt is a performance hint from a successful publication on main.
# Require the exact revision and both catalog hashes, a complete, independently
# checked footprint and the live asset inventory before skipping a duplicate.
published_bands() {
    local source=$1 active=$2 frozen=$3 receipt=$4
    [[ -f $receipt ]] &&
        [[ $(<"$receipt") == "$GITHUB_SHA $source $(hash_file "$active")" ]] &&
        jq -e --arg sha "$source" '.sourceCatalogSHA256==$sha and
            .progress.complete==true and .progress.pending==[]' "$active" >/dev/null &&
        check_bands "$frozen" "$active"
}
# Automatic follow-up runs can check the exact bytes already validated by
# the publisher on this commit. A cache miss or any uncertainty takes the
# normal native validation and generation path.
unchanged_bands() {
    local receipt=$1 input=$state/input.json active=$state/active.json
    local frozen=$state/frozen.json sha
    [[ -s $receipt ]] || return 1
    open_release "$build_tag" read || return 1
    retry download_asset "$build_tag" catalog.json "$input" || return 1
    sha=$(hash_file "$input") || return 1
    matches "$build_tag" "$sha.catalog.json" "$sha" || return 1
    chart_product
    open_release "$public_tag" read || return 1
    retry download_asset "$public_tag" catalog.json "$active" || return 1
    frozen_coverage > "$frozen" || return 1
    published_bands "$sha" "$active" "$frozen" "$receipt" || return 1
    check_coverage "$frozen" "$input" || return 1
    check_coverage "$active" "$input" || return 1
    public_assets "$active" || return 1
    retry download_asset "$public_tag" charts.json.zst "$state/active.zst" || return 1
    catalog_references "$active" "$state/active.zst" > "$state/live" || return 1
    verify_inventory "$state/live" || return 1
    require_current_input "$input"
}
# Every candidate and every reuse receipt must satisfy current source policy.
public_assets() {
    local active=$1
    python3 "$(dirname "${BASH_SOURCE[0]}")/check-depth.py" "$market" "$active" || return 1
    public_inventory "$active"
}
# A digest-pinned previous release is a coverage and storage baseline only.
# Its source edition may have been replaced in the current registry.
public_inventory() {
    local active=$1
    # Never use unchecked strings as release tags or file paths. Only v7
    # regional packs and the immutable catalog belong in this inventory.
    jq -e --arg market "$market" --arg base "https://github.com/$repo/releases/download/" '
        . as $catalog |
        (.profile | contains("Not for navigation")) and
        (.attribution | contains("© OpenStreetMap contributors, ODbL 1.0 https://www.openstreetmap.org/copyright")) and
        (.tiles | type=="array") and
        (all(.tiles[];
            .pack as $pack | ($catalog.assets | has($pack)) and
            (if has("depth") then
                (.depth.sha256 | type=="string" and test("^[a-f0-9]{64}$")) and
                (.depth.bytes | type=="number" and .==floor and .>0 and .<=4194304)
             else true end))) and
        (.localEvaluation | not) and .format==7 and .schema==7 and (.assets | type=="object" and length > 0) and all(.assets | to_entries[];
            (.value.url | split("/")[-2]) as $tag |
            (.value.bytes | type=="number" and .==floor and .>0) and
            .key == (.value.sha256 + (if .value.kind then "." + .value.kind else ".pack" end)) and
            (.value.sha256 | test("^[a-f0-9]{64}$")) and
            ($tag | test("^tiles-"+$market+"-v7-[ns][0-9]+-[ew][0-9]+$")) and
            .value.url == ($base + $tag + "/" + .key))' "$active" >/dev/null || return 1
}
# Country workflows assemble the entire snapshot without retaining regional
# packs. Use the live source timestamps as a floor, including across retries.
check_country_dates() {
    jq -e --slurpfile previous "$1" '
        def stamp:
            .sourceInventory | select(type=="object" and length>0) |
            [.[].date | fromdateiso8601] | unique | select(length==1) | .[0];
        stamp as $new |
        if ($previous[0]|has("sourceInventory")) then
            $new >= ($previous[0]|stamp)
        else
            # Only the frozen grid of a first publication has no source dates.
            ($previous[0]|has("format")|not) and $previous[0].tiles==[]
        end
    ' "$2" >/dev/null || { echo "Stale or invalid country snapshot" >&2; return 1; }
}
publication_baseline() {
    if jq -e 'has("catalog.json")' "$state/assets/$catalog_tag" >/dev/null; then
        retry download_asset "$catalog_tag" catalog.json "$state/active.json"
        local sha
        sha=$(hash_file "$state/active.json")
        matches "$catalog_tag" "$sha.catalog.json" "$sha" || return 1
        public_inventory "$state/active.json" || return 1
        # The record is written first, so an interrupted publication can leave
        # the client catalog of the previous build. Keep every file of both.
        # The first publication of a market can stop before it has either.
        if jq -e 'has("charts.json.zst")|not' "$state/assets/$catalog_tag" >/dev/null; then
            echo "Completing an interrupted first publication" >&2
            catalog_references "$state/active.json" > "$state/live" || return 1
            check_coverage "$state/active.json" "$1"
            return
        fi
        retry download_asset "$catalog_tag" charts.json.zst "$state/active.zst"
        sha=$(hash_file "$state/active.zst")
        matches "$catalog_tag" "$sha.charts.json.zst" "$sha" || return 1
        if ! catalog_references "$state/active.json" "$state/active.zst" > "$state/live"; then
            echo "Completing an interrupted publication" >&2
            inventory_of "$state/active.zst" > "$state/sealed.json" || return 1
            catalog_references "$state/active.json" |
                jq --arg catalog "$catalog_tag" --arg sha "$sha" --argjson bytes "$(stat -c%s "$state/active.zst")" \
                    --slurpfile sealed "$state/sealed.json" '
                    ($sealed[0].releases | map_values(map_values({sha256,bytes}))) * . |
                    .[$catalog][$sha+".charts.json.zst"] = {sha256:$sha,bytes:$bytes}' > "$state/live"
        fi
    else
        frozen_coverage > "$state/active.json"
    fi
    echo "Coverage baseline $(hash_file "$state/active.json")"
    check_coverage "$state/active.json" "$1"
}
baseline() {
    local report
    mkdir -p "$state/prior"
    open_release "$catalog_tag" create
    if ! jq -e 'has("catalog.json")' "$state/assets/$catalog_tag" >/dev/null; then
        # No active pointer yet. The first batch must materialize all its own packs.
        printf '{"sources":{},"tiles":[]}\n' > "$state/prior/catalog.json"
        return 0
    fi
    jq -e '."catalog.json".size>0 and ."catalog.json".size<=33554432' "$state/assets/$catalog_tag" >/dev/null
    retry download_asset "$catalog_tag" catalog.json "$state/catalog.json"
    references "$state/catalog.json" > "$state/live"
    verify_inventory "$state/live"
    report=$(jq -er '.assets|keys|map(select(endswith(".preservation.json")))|select(length==1)|.[0]' "$state/catalog.json")
    retry download_asset "$build_tag" "$report" "$state/prior/$report"
    cp "$state/catalog.json" "$state/prior/catalog.json"
}
write_asset() {
    local tag=$1 path=$2 key=${2##*/} h args=() pause id
    h=$(hash_file "$path") || return 1
    if [[ $tag == "$catalog_tag" && ( $key == catalog.json || $key == charts.json.zst ) ]]; then
        args=(--clobber)
    else
        [[ $key == "$h".* ]] || return 1
    fi
    for pause in 1 3 8 16; do
        if matches "$tag" "$key" "$h"; then return 0; fi
        if (( ! ${#args[@]} )) && jq -e --arg k "$key" 'has($k)' "$state/assets/$tag" >/dev/null; then
            # An interrupted upload can reserve the full Content-Length.
            # Recheck the exact asset before removing a digestless starter.
            local bytes
            bytes=$(stat -c%s "$path") || return 1
            if ! id=$(jq -er --arg k "$key" --argjson bytes "$bytes" '
                .[$k] | select(.state=="starter" and .digest==null and
                    (.size==0 or .size==$bytes)) | .id' "$state/assets/$tag"); then
                echo "Refusing to replace immutable $tag/$key (expected sha256:$h)" >&2
                jq --arg k "$key" '.[$k]' "$state/assets/$tag" >&2
                return 1
            fi
            if [[ ! $id =~ ^[0-9]+$ ]] || ! api "releases/assets/$id" |
                jq -e --arg k "$key" --slurpfile cached "$state/assets/$tag" '
                    .name==$k and {id,state,size,digest}==$cached[0][$k]' >/dev/null; then
                echo "Could not confirm interrupted upload for $tag/$key" >&2
                return 1
            fi
            api "releases/assets/$id" --method DELETE || return 1
        fi
        await_quota "$upload_reserve"
        gh release upload "$tag" "$path" --repo "$repo" "${args[@]}" || true
        sleep "$pause"
        inventory "$tag" || return 1
    done
    matches "$tag" "$key" "$h" || { echo "Upload verification failed $tag/$key" >&2; return 1; }
}
projected_count() {
    jq --arg tag "$1" --arg catalog "$catalog_tag" --slurpfile next "$state/next" '
        . + $next[0][$tag] + (if $tag==$catalog then {"catalog.json":1,"charts.json.zst":1} else {} end) | length' "$state/assets/$1"
}
reserve() {
    local tag=$1 count id
    count=$(projected_count "$tag")
    if (( count >= 850 )) && [[ -s $state/live ]]; then
        # Retain both the live snapshot and the entire candidate. Never
        # retire unrecognized files, nor any assets of another release.
        jq -r --arg tag "$tag" --slurpfile next "$state/next" --slurpfile live "$state/live" '
            (($live[0][$tag]//{}) + $next[0][$tag]) as $keep |
            to_entries | sort_by(.value.id)[] |
            select(.key | test("^[a-f0-9]{64}\\.(pack|depth|names|waterways|charts\\.json\\.zst|catalog\\.json|preservation\\.json|osm\\.pbf|preview\\.png|measurements\\.json)$")) |
            select($keep[.key]==null) | .value.id' "$state/assets/$tag" > "$state/retire"
        while read -r id; do
            api "releases/assets/$id" --method DELETE
            count=$((count-1))
            if (( count < 750 )); then break; fi
            sleep 1
        done < "$state/retire"
        inventory "$tag"
        count=$(projected_count "$tag")
    fi
    (( count <= 1000 )) || { echo "Release $tag would need $count assets" >&2; return 1; }
}
# Bash suppresses ERR traps in functions called from a conditional.
publication_error() {
    echo "Publication failed at ${BASH_SOURCE[1]}:${BASH_LINENO[0]} in ${FUNCNAME[1]} ($1)" >&2
}
stage_release() {
    local tag=$1 dir=$2 key
    local -a pending=()
    missing "$tag" "$state/next" > "$state/missing" || { publication_error "missing $tag"; return 1; }
    [[ -s $state/missing ]] || return 0
    while read -r key; do
        if [[ ! -f $dir/$key || $key != "$(hash_file "$dir/$key")".* ]]; then
            echo "Missing or invalid local file for $tag/$key" >&2
            return 1
        fi
        if jq -e --arg k "$key" 'has($k)' "$state/assets/$tag" >/dev/null; then continue; fi
        pending+=("$dir/$key")
    done < "$state/missing"
    if [[ $catalog_tag == "$public_tag" ]]; then
        # gh resolves the release for each invocation. Share that lookup
        # across companions, then reconcile even a partially uploaded batch.
        local i
        echo "Staging ${#pending[@]} new assets for $tag" >&2
        for ((i=0; i<${#pending[@]}; i+=32)); do
            await_quota "$upload_reserve"
            if ! gh release upload "$tag" "${pending[@]:i:32}" --repo "$repo"; then
                echo "Rechecking incomplete batch at offset $i in $tag" >&2
                break
            fi
        done
    else
        local path n=0
        for path in "${pending[@]}"; do
            if (( n++ % 16 == 0 )); then await_quota "$upload_reserve"; fi
            gh release upload "$tag" "$path" --repo "$repo" &
            if (( $(jobs -pr | wc -l) >= 3 )); then wait -n || true; fi
        done
        wait
    fi
    inventory "$tag" || { publication_error "inventory $tag"; return 1; }
    missing "$tag" "$state/next" > "$state/missing" || { publication_error "missing $tag"; return 1; }
    while read -r key; do
        write_asset "$tag" "$dir/$key" || { publication_error "write_asset $tag/$key"; return 1; }
    done < "$state/missing"
}
# A retried publisher may be holding a plan that a later run superseded.
# Re-read the working pointer before committing even if uploads took time.
require_current_input() {
    local sha
    sha=$(hash_file "$1") || return 1
    if [[ -f $state/ids/$build_tag ]]; then
        inventory "$build_tag" || return 1
    else
        open_release "$build_tag" read || return 1
    fi
    if ! matches "$build_tag" catalog.json "$sha" ||
       ! matches "$build_tag" "$sha.catalog.json" "$sha"; then
        echo "Working catalog changed. Run a new plan before publishing." >&2
        return 1
    fi
}
# Model updates must preserve the independently rebuilt geography and
# surveys. For an existing modeled product also reconstruct its exact bytes.
verify_europe_models() (
    local prior=$1 next=$2 surveys=$3 replay
    [[ $market == europe && -s $surveys ]] || return 1
    python3 "$(dirname "${BASH_SOURCE[0]}")/check-depth.py" europe "$next" || return 1
    jq -e --slurpfile old "$surveys" '
        def geography: del(.generation,.hydrography,.tiles[].depth);
        $old[0] as $base |
        (.tiles | INDEX(.id)) as $rows |
        (.hydrography | with_entries(select(.value.kind!="modeled"))) == $base.hydrography and
        any(.hydrography[]; .kind=="modeled") and
        (geography == ($base | geography)) and
        all($base.tiles[] | select(has("depth")); .depth == $rows[.id].depth)
    ' "$next" >/dev/null || return 1
    if cmp -s "$prior" "$surveys"; then return 0; fi
    replay=$(mktemp -d) || return 1
    trap 'rm -rf "$replay"' EXIT
    # A reviewed registry or sampling-policy expansion may change the
    # geometry of every modeled frame. The immutable prior is a coverage
    # floor, not a candidate satisfying the new registry. Independently
    # validate its inventory, preserve all previous depth-covered cells,
    # and reproduce the new product from the frozen survey-only catalog.
    if ! python3 "$(dirname "${BASH_SOURCE[0]}")/check-depth.py" europe "$prior"; then
        public_inventory "$prior" || return 1
        python3 "$(dirname "${BASH_SOURCE[0]}")/check-depth.py" europe "$next" --coverage-floor "$prior" || return 1
        cp "$surveys" "$replay/catalog.json" &&
            /usr/bin/python3 tools/bathymetry.py europe "$replay/catalog.json" &&
            cmp -s "$next" "$replay/catalog.json"
        return $?
    fi
    # A finer mask can legitimately clip existing model blocks. Rebuild
    # both sides from the same pinned inputs and surveys. Never discard
    # old layers from the candidate and call the result an exact replay.
    if jq -e --slurpfile old "$prior" '
        def grids: [.hydrography[] | select(.switch=="DE_BSH")] | length;
        grids==2 and ($old[0]|grids)==0
    ' "$next" >/dev/null; then
        mkdir "$replay/old" "$replay/new" || return 1
        cp "$surveys" "$replay/new/catalog.json" &&
            /usr/bin/python3 tools/bathymetry.py europe "$replay/new/catalog.json" &&
            cmp -s "$next" "$replay/new/catalog.json" || return 1
        cp "$surveys" "$replay/old/catalog.json" &&
            OSEA_ENABLE_DE_BSH=OFF /usr/bin/python3 tools/bathymetry.py europe "$replay/old/catalog.json" || return 1
        next="$replay/old/catalog.json"
        if cmp -s "$prior" "$next"; then return 0; fi
    fi
    cp "$surveys" "$replay/catalog.json" &&
        ./osea-bathymetry --replay-models "$prior" "$next" "$replay/catalog.json" &&
        cmp -s "$prior" "$replay/catalog.json"
)
compare_bands() {
    local prior=$1 next=$2
    if [[ ! -s $prior ]]; then
        echo "No verified public baseline is available for comparison"
    elif [[ $(jq -er .sourceCatalogSHA256 "$prior") == $(jq -er .sourceCatalogSHA256 "$next") ]]; then
        if ! jq -e --slurpfile next "$next" '
            .publicBounds == $next[0].publicBounds and .coveragePolicy == $next[0].coveragePolicy and
            .detailExclusionsSha256 == $next[0].detailExclusionsSha256
        ' "$prior" >/dev/null; then
            check_bands "$prior" "$next" || return 1
            echo "Public coverage policy updated separately from passage policy, all required charts preserved"
            return 0
        fi
        if jq -e 'has("passagePolicy")|not' "$prior" >/dev/null; then
            check_bands "$prior" "$next" || return 1
            echo "Passage policy updated with all existing coverage and view counts preserved or expanded"
            return 0
        fi
        if ! jq -e --slurpfile next "$next" '.bands==$next[0].bands' "$prior" >/dev/null; then
            check_bands "$prior" "$next" || return 1
            echo "Updated band table with identical broad slices, Approach counts and full detail"
            return 0
        fi
        if ! jq -e --slurpfile next "$next" '.broadSurface==$next[0].broadSurface' "$prior" >/dev/null; then
            check_bands "$prior" "$next" || return 1
            public_assets "$next" || return 1
            echo "Verified finer B1–B3 shorelines with unchanged detail and depth references"
            return 0
        fi
        if ! cmp -s "$prior" "$next"; then
            if verify_europe_models "$prior" "$next" "${3:-}"; then
                echo "Verified European model update with identical geography and survey supplements"
                return 0
            fi
            echo "Catalog mismatch for the same working snapshot" >&2
            return 1
        fi
        echo "Identical catalog and all pack digests for the same source snapshot"
    else
        echo "Source snapshots differ. Full catalog hashes are not comparable."
        if jq -e --slurpfile prior "$prior" '.assets==$prior[0].assets and .tiles==$prior[0].tiles' "$next" >/dev/null; then
            echo "All pack digests and chart rows still match"
        else
            echo "Chart rows or packs changed between snapshots"
        fi
    fi
}
# Write what clients download beside a build record. OSEA_SIGNING_KEY can hold
# an Ed25519 private key in PEM form. Without it the catalog is not signed.
seal() {
    local key
    if [[ -z ${OSEA_SIGNING_KEY:-} ]]; then "$exe" client-catalog "$1" "$2" >&2; return; fi
    key=$(mktemp "$state/key.XXXXXXXX") || return 1
    printf '%s\n' "$OSEA_SIGNING_KEY" > "$key"
    "$exe" client-catalog "$1" "$2" "$key" >&2 || { rm "$key"; return 1; }
    rm "$key"
}
# Everything a client can download for one build: its catalog and all files.
client_bytes() {
    seal "$1" "$2" || return 1
    inventory_of "$2/charts.json.zst" > "$state/client.json" || return 1
    jq --argjson catalog "$(stat -c%s "$2/charts.json.zst")" '$catalog+([.releases[][].bytes]|add)' "$state/client.json"
}
publish_snapshot() {
    local dir=$1 next=$1/catalog.json tag key
    local -a client=()
    if [[ $catalog_tag == "$public_tag" ]]; then
        seal "$next" "$dir" || { publication_error "seal"; return 1; }
        client=("$dir/charts.json.zst")
    fi
    references "$next" "${client[@]}" > "$state/next"
    jq -r 'keys[]' "$state/next" > "$state/tags"
    echo "GitHub API requests left, reset time and hourly allowance: $(quota)" >&2
    while read -r tag; do
        await_quota "$upload_reserve"
        open_release "$tag" create
        reserve "$tag"
    done < "$state/tags"
    while read -r tag; do
        if [[ $tag != "$catalog_tag" ]]; then
            stage_release "$tag" "$dir" || { publication_error "stage_release $tag"; return 1; }
        fi
    done < "$state/tags"
    stage_release "$catalog_tag" "$dir" || { publication_error "stage_release $catalog_tag"; return 1; }
    verify_inventory "$state/next" || { publication_error "verify_inventory"; return 1; }
    if [[ -n ${2:-} ]]; then
        require_current_input "$2" || { publication_error "require_current_input"; return 1; }
    fi
    # Clients follow the last pointer. Everything it names is already there.
    for key in "$next" "${client[@]}"; do
        write_asset "$catalog_tag" "$key" || { publication_error "write_asset $catalog_tag/${key##*/}"; return 1; }
        retry download_asset "$catalog_tag" "${key##*/}" "$state/check"
        cmp "$key" "$state/check"
    done
    cp "$next" "$state/catalog.json"
    mv "$state/next" "$state/live"
    echo "Published $(hash_file "$next").catalog.json"
    jq -r 'to_entries[] | "\(.key)  \(.value | length) immutable assets"' "$state/live"
}
promote() {
    local dir=$1 next=$1/catalog.json report unchanged
    "$exe" validate "$next"
    report=$(jq -er '.assets|keys[]|select(endswith(".preservation.json"))' "$next")
    unchanged=no
    if [[ -s $state/catalog.json ]]; then
        unchanged=$("$exe" unchanged "$state/catalog.json" "$next")
    fi
    if [[ $unchanged == no ]]; then publish_snapshot "$dir"; fi
    cp "$dir/$report" "$state/prior/"
    cp "$next" "$state/prior/catalog.json"
}
install_files() {
    local root=$1 key url h
    while IFS=$'\t' read -r key url h; do
        fetch "$url" "$root/$key" "$h" 134217728 || return 1
        [[ $(hash_file "$root/$key") == "$h" ]] || return 1
    done < "$root/incoming.tsv"
    rm "$root/incoming.tsv"
}
# Fetch the published charts the way any other client does.
install_charts() {
    local root=$1
    fetch "https://github.com/$repo/releases/download/$catalog_tag/charts.json.zst" "$root/incoming.zst" "" 33554432 || return 1
    inventory_of "$root/incoming.zst" > "$root/incoming.json" || return 1
    jq -er '.releases[] | to_entries[] | [.key,.value.url,.value.sha256] | @tsv' "$root/incoming.json" > "$root/incoming.tsv" || return 1
    rm "$root/incoming.json"
    install_files "$root" || return 1
    "${OSEA_INSPECT:-./osea-inspect}" "$root/incoming.zst" --verify || return 1
    mv "$root/incoming.zst" "$root/charts.json.zst"
}
install_tiles() {
    local root=$1 mode=${2:-all} url key h
    mkdir -p "$root"
    if [[ $catalog_tag == "$public_tag" ]]; then install_charts "$root"; return; fi
    fetch "https://github.com/$repo/releases/download/$catalog_tag/catalog.json" "$root/incoming.json" "" 33554432 || return 1
    "$exe" "$validate_index" "$root/incoming.json" || return 1
    jq -r --arg mode "$mode" '.assets|to_entries[]|select($mode=="all" or (.key|endswith(".pack")))|[.key,.value.url,.value.sha256] | @tsv' \
        "$root/incoming.json" > "$root/incoming.tsv" || return 1
    install_files "$root" || return 1
    "${OSEA_INSPECT:-./osea-inspect}" "$root/incoming.json" --verify || return 1
    mv "$root/incoming.json" "$root/catalog.json"
}
if [[ ${BASH_SOURCE[0]} == "$0" ]]; then
    [[ $1 == install ]]
    chart_product
    install_tiles "${@:2}"
fi
