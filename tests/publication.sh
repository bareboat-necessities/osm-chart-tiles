#!/usr/bin/env bash
# Copyright (c) 2026 Mikhail Grushinskiy
source tests/common.sh
source tools/release.sh
setup '[0,0,0.5,0.25]' -1 -1 1 0.125
plan=$root/plan
jq -c --arg translation "$(hash_file "$OSEA_CONFIG/translation.json")" \
    --arg binding "$(hash_file "$OSEA_CONFIG/bindings.json")" '
    . + {translationSha256:$translation,bindingIndex:$binding,shoreMetres:50,roadMetres:200,
         sourceOrder:["a"],inlandPolicySha256:"fixture",inlandIndexSha256:"fixture"}
' > "$plan" <<'EOF'
{"policy":{"contextDegrees":0.06},"sources":{"a":"test"},"indexSha256":"fixture","pilot":null,
"jobs":{"west":{"inputs":["a"],"cells":[[[0,0],["a"]]]},"east":{"inputs":["a"],"cells":[[[1,0],["a"]]]},"north":{"inputs":["a"],"cells":[[[0,1],["a"]],[[-1,0],["a"]]]}}}
EOF
build() {
    pbf "$1" a
    "$exe" route "$plan" a "$root/a.osm.pbf" "$root"
    "$exe" group "$plan" "$root" "$root" "$root/out" west east north
}
build original
# Verify a grouped dispatch spanning two producer pages and a retry run.
(
    mkdir "$root/worker"
    ln -s "$PWD/tools" "$root/worker/"
    cd "$root/worker"
    echo unrelated > a.9.9.route.zst
    # New producers compress the journal. The other two sources are older.
    zstd -q "$root/a.versions" -o a.versions.zst
    zip -q -j -0 a.zip a.9.9.route.zst "$root/a.json" a.versions.zst "$root/"*.route.zst
    for k in b c; do
        echo '{}' > "$k.json"
        touch "$k.versions"
        zip -q "$k.zip" "$k.json" "$k.versions"
    done
    jq '{jobs:{west:{inputs:["a","b"],cells:(.jobs.west.cells+.jobs.north.cells)},
               east:{inputs:["a","b","c"],cells:.jobs.east.cells}}}' "$plan" > regions.json
    jq -cn --arg a "$(hash_file a.zip)" --arg b "$(hash_file b.zip)" '
        [{artifacts:[{id:17,name:"pbf-a",expired:false,digest:("sha256:"+$a)}]},
         {artifacts:[{id:18,name:"pbf-b",expired:false,digest:("sha256:"+$b)}]}]' > pages
    gh() {
        [[ $1 == api ]] || return 1
        case "$2" in
            repos/*/actions/runs/42/artifacts?per_page=100)
                [[ $3 == --paginate && $4 == --slurp ]] || return 1
                cat pages ;;
            repos/*/actions/artifacts/17/zip) cat a.zip ;;
            repos/*/actions/artifacts/18/zip) cat b.zip ;;
            repos/*/actions/artifacts/19/zip) cat c.zip ;;
            repos/*/actions/artifacts/20/zip) cat plan.zip ;;
            repos/*/actions/runs/41/artifacts?per_page=100)
                echo '[{"artifacts":[{"id":19,"name":"pbf-b","expired":false,"expires_at":"2999-01-01T00:00:00Z"}]}]' ;;
            repos/*/actions/workflows/coast.yml/runs\?*) cat prior ;;
            repos/*/actions/workflows/route.yml/runs\?*) cat recovered ;;
            *) return 1 ;;
        esac
    }
    export -f gh
    unset state GH_TOKEN
    export MEMBERS='["west","east"]' ROUTED
    # Retry only failed downloads in this batch, even if outputs from
    # earlier attempts or unrelated sources are present on other pages.
    export GITHUB_RUN_ID=42 ATTEMPT=3 SOURCES='["slovenia","south-fed-district","a","b"]'
    cp pages originals
    jq '.[0].artifacts += (["retry-3-a","retry-2-b","retry-3-unrelated","retry-3-slovenia"] |
            map({name:.,expired:false})) |
        .[1].artifacts += [{name:"retry-3-south-fed-district",expired:false},
                           {name:"pbf-slovenia",expired:true}]' originals > pages
    [[ $(bash tools/actions.sh retry-list) == '["slovenia","south-fed-district"]' ]]
    jq '.[1].artifacts += [{name:"pbf-slovenia",expired:false}]' pages > next
    mv next pages
    ATTEMPT=4
    jq '.[1].artifacts += [{name:"retry-4-south-fed-district",expired:false}]' pages > next
    mv next pages
    [[ $(bash tools/actions.sh retry-list) == '["south-fed-district"]' ]]
    SOURCES='["slovenia","a","b"]'
    [[ $(bash tools/actions.sh retry-list) == '[]' ]]
    sleep() { :; }
    export -f sleep
    SOURCES='["unknown"]'
    reject bash tools/actions.sh retry-list
    source tools/actions.sh
    echo '{}' > absent
    [[ $(missing_inputs "$plan" absent) == *'for a (3 dependent regions)' ]]
    # A final poll may find a producer upload or a recovered extract
    # after the last round of scheduling.
    echo '{"pbf-a":{"id":17}}' > present
    available_inputs absent present > available
    [[ -z $(missing_inputs "$plan" available) ]]
    available_inputs present absent > available
    [[ -z $(missing_inputs "$plan" available) ]]
    # Two slow workers must not occupy all eight retry slots. The other
    # six have already delivered, one via a concurrent producer rerun.
    echo '["a","b","c","d","e","f","g","h"]' > batch
    echo '{"inputs":["a","b","c","d","e","f","g","h","z","x","y","i","j","k","l"]}' > queue
    jq '(.inputs+["stale"]) | map({key:("retry-1-"+.),value:{}}) | from_entries' queue > failed
    echo '{}' > attempts
    [[ $(retry_batch 2 queue failed absent attempts) == "$(cat batch)" ]]
    [[ $(retry_batch 2 queue failed absent attempts batch) == '[]' ]]
    jq '.["pbf-a"]={}' failed > listing
    jq '.[1:6] | map({key:("pbf-"+.),value:{}}) | from_entries' batch > received.json
    jq 'map({key:.,value:2}) | from_entries' batch > attempts
    [[ $(retry_batch 2 queue listing received.json attempts batch) == '["z","x","y","i","j","k"]' ]]
    [[ $(retry_batch 3 queue listing received.json attempts batch) == '[]' ]]
    [[ $(retry_batch 3 queue listing received.json attempts) == '["g","h"]' ]]
    echo '["z","x","y","i","j"]' > next-batch
    [[ $(retry_batch 2 queue listing received.json attempts batch next-batch) == '["k"]' ]]
    echo '{}' > attempts
    [[ $(retry_batch 2 queue failed absent attempts | jq length) == 8 ]]
    [[ $(recovery_slots=16 retry_batch 2 queue failed absent attempts | jq length) == 15 ]]
    # A stopped producer leaves extracts without any result. Route those too.
    echo '{"inputs":["a","b","c"]}' > stopped
    echo '{"pbf-a":{"id":1},"retry-1-b":{"id":2},"plan":{"id":3}}' > partial
    unrouted_inputs stopped partial > reported
    [[ $(jq -c 'keys' reported) == '["pbf-a","plan","retry-1-b","retry-1-c"]' ]]
    [[ $(retry_batch 2 stopped reported absent attempts) == '["b","c"]' ]]
    mv originals pages
    state=$PWD
    # A build may reuse extracts that an earlier build on main routed from the
    # same map files with the same code. It leaves those of other plans, pull
    # requests, old interrupted builds and artifacts about to expire.
    (
        scratch=$(mktemp -d "$root/scratch.XXXX")
        author=(-c user.name=fixture -c user.email=fixture@example.org)
        git init -q
        mkdir -p config generator include/osea
        echo pinned > config/policy
        for file in "${route_code[@]}" generator/packs.cpp; do echo "$file" > "$file"; done
        git add config generator include CMakeLists.txt
        git "${author[@]}" commit -q -m producer
        first=$(git rev-parse HEAD)
        echo updated > config/policy
        echo faster > generator/packs.cpp
        git "${author[@]}" commit -qam updated
        REVISION=$first bash tools/actions.sh producer-config
        [[ $(cat config/policy) == pinned ]]
        git restore -- config
        export GITHUB_REPOSITORY=$repo GITHUB_REF=refs/heads/main GITHUB_RUN_ID=43
        run() {
            jq -n --arg repo "$repo" --arg sha "$first" "{head_repository:{full_name:\$repo},head_branch:\"main\",
                head_sha:\$sha,path:\".github/workflows/coast.yml\",event:\"push\",id:42,conclusion:\"success\",
                updated_at:(now-36000|todate)} | $1 | {workflow_runs:[.]}" > prior
        }
        pack() {
            jq "$1" regions.json > old.json
            mkdir -p packed
            cp old.json packed/regions.json
            echo "${2:-{\}}" > packed/routes.json
            echo '{}' > packed/plan.json
            rm -f plan.zip
            zip -qj plan.zip packed/*.json
            jq --arg h "$(hash_file plan.zip)" "map(.artifacts|=map(.expires_at=(now+${3:-500000}|todate))) |
                .[0].artifacts += [{name:\"plan\",expired:false,id:20,digest:(\"sha256:\"+\$h),expires_at:(now+500000|todate)}]" initial > pages
        }
        found() { bash tools/actions.sh find-routes && jq -ceS 'map_values([.id,.run])' routes.json; }
        cp regions.json members
        cp pages initial
        jq '.sources.b="b" | .sourceOrder=["a","b"]' "$plan" | jq --slurpfile m members '.jobs=$m[0].jobs |
            .jobs.east.inputs=["a","b"] | del(.jobs.east.cells[][1][]|select(.=="c")) | .jobs.west.cells[0][1]=["a","b"]' > regions.json
        echo '{"workflow_runs":[]}' > recovered
        run . && pack .
        [[ $(found) == '{"pbf-a":[17,42],"pbf-b":[18,42]}' ]]
        # The coordinator checks that the reused extracts still exist.
        [[ $(state=$scratch present_routes routes.json | jq -c 'map_values(keys)') == '{"pbf-a":["digest","id"],"pbf-b":["digest","id"]}' ]]
        # It opens releases with the same state, which needs a folder "ids".
        [[ ! -e $scratch/ids || -d $scratch/ids ]]
        jq '.[1].artifacts[0].expired=true' pages > next && mv next pages
        [[ $(state=$scratch present_routes routes.json | jq -c keys) == '["pbf-a"]' ]]
        # Another map file, more cells, another order or other padding differ.
        for change in '.sources.a="other"' '.jobs.west.cells += [[[7,7],["a"]]]'; do
            pack "$change"
            [[ $(found) == '{"pbf-b":[18,42]}' ]]
        done
        for change in '.sourceOrder=["b","a"]' '.policy.contextDegrees=1' '.routingFormat=1'; do
            pack "$change"
            [[ $(found) == '{}' ]]
        done
        pack . '{}' 80000
        [[ $(found) == '{}' ]]
        # An extract can come from an older build, or from a run that repeated
        # a failed download.
        cp initial complete
        jq '.[1].artifacts=[]' complete > initial
        pack . '{"pbf-b":{"id":7,"run":40,"expires_at":"2999-01-01T00:00:00Z"}}'
        [[ $(found) == '{"pbf-a":[17,42],"pbf-b":[7,40]}' ]]
        pack . '{"pbf-b":{"id":7,"run":40,"expires_at":"2020-01-01T00:00:00Z"}}'
        [[ $(found) == '{"pbf-a":[17,42]}' ]]
        jq -n --arg repo "$repo" '{workflow_runs:[{id:44,display_title:"Route coastal extracts from 41"},
            {id:41,display_title:"Route coastal extracts from 42"}] |
            map(. + {head_branch:"main",head_repository:{full_name:$repo}})}' > recovered
        [[ $(found) == '{"pbf-a":[17,42],"pbf-b":[19,41]}' ]]
        echo '{"workflow_runs":[]}' > recovered
        mv complete initial
        pack .
        for change in '.event="pull_request"' '.head_branch="other"' '.id=43' '.conclusion="cancelled"' '.head_sha="'"${first//[0-9]/0}"'"'; do
            run "$change"
            [[ $(found) == '{}' ]]
        done
        run '.conclusion="cancelled" | .updated_at=(now-60|todate)'
        [[ $(found) == '{"pbf-a":[17,42],"pbf-b":[18,42]}' ]]
        run .
        # A plan after a change of the code alone keeps the map day of the last
        # build, as long as at least half of its extracts remain.
        dated() {
            local url=https://download.geofabrik.de/europe
            pack ".sources+={a:\"$url/a-$1.osm.pbf\",b:\"$url/b-$2.osm.pbf\"}"
        }
        day() { bash tools/actions.sh routes-day; }
        dated 261223 261223
        [[ $(day) == 261223 ]]
        jq '.[1].artifacts[0].expired=true' pages > next && mv next pages
        [[ $(day) == 261223 ]]
        jq 'map(.artifacts|=map(select(.name=="plan")))' pages > next && mv next pages
        [[ -z $(day) ]]
        dated 261223 261224
        [[ -z $(day) ]]
        dated 261223 261223
        echo changed > generator/model.cpp
        git "${author[@]}" commit -qam changed
        [[ -z $(day) ]]
        pack .
        [[ $(found) == '{}' ]]
        mv initial pages
        mv members regions.json
    )
    artifacts 42 > producer
    jq -n --arg h "$(hash_file c.zip)" '{"pbf-c":{id:19,digest:("sha256:"+$h)}}' > retries
    available_inputs retries producer > available
    echo '{"done":{},"gaps":{}}' > work
    ROUTED=$("$exe" ready regions.json available work 1 9 | jq -ce '.[0].artifacts')
    rm pages  # workers must never list the producer again
    # A failure while reading single cells falls back to the complete archives.
    python3() { [[ $1 == tools/routed-inputs.py ]]; mkdir "$3"; touch "$3/a.json"; return 1; }
    export -f python3
    export GH_TOKEN=fixture
    bash tools/actions.sh inputs
    unset GH_TOKEN
    for file in "$root/a.json" "$root/a.versions" "$root/"*.route.zst b.json b.versions c.json c.versions; do
        cmp "$file" "routed/${file##*/}"
    done
    [[ ! -e routed/a.9.9.route.zst ]]
    mv routed good
    printf x >> b.zip
    reject bash tools/actions.sh inputs
    mv routed damaged
    ROUTED=$(jq -c 'del(.b)' <<< "$ROUTED")
    reject bash tools/actions.sh inputs
    [[ ! -e routed ]]
)
"$exe" batch "$plan" "$root/out" "$root/first" - west east north
"$exe" audit "$root/first"
# Select every publishable region in one pass. Changed edges hold a region
# until its neighbours arrive, including ones exposed by another held job.
pick() { "$exe" compatible "$plan" "$1" "$2" "${@:3}" | paste -sd' '; }
[[ $(pick "$root/out" - west east north) == 'west east north' ]]
[[ $(pick "$root/out" "$root/first" east) == east ]]
(
    # The west cell adjoins east (E), and both cells of north (N and W).
    mkdir "$root/edges"
    cp "$root/out/"worker-*.json "$root/edges/"
    shift_edge() {
        local job=$1 cell=$2 a=$3 z=$4
        jq --argjson i "$cell" --argjson a "$a" --argjson z "$z" '
            .edges |= [to_entries[] | if (.key/20|floor)==$i and .value[1]==$a and .value[2]==$z
                       then .value[3]=("f"*64) else . end | .value]' \
            "$root/edges/worker-$job.json" > "$root/edge.tmp"
        ! cmp -s "$root/edge.tmp" "$root/edges/worker-$job.json"
        mv "$root/edge.tmp" "$root/edges/worker-$job.json"
    }
    shift_edge west 0 '[2500000,0]' '[2500000,2500000]'
    # A mismatch with the prior catalog holds only the changed region.
    [[ $(pick "$root/edges" "$root/first" west north) == north ]]
    # Two incoming regions that disagree are both held.
    [[ $(pick "$root/edges" - west east north) == north ]]
    [[ $(pick "$root/edges" "$root/first" west east north) == north ]]
    # Once the neighbour has the same new edge, both can be published.
    shift_edge east 0 '[2500000,0]' '[2500000,2500000]'
    [[ $(pick "$root/edges" "$root/first" west east) == 'west east' ]]
    [[ $(pick "$root/edges" "$root/first" east) == '' ]]
    # North now needs a newer west too, and west needs a newer east.
    shift_edge west 0 '[0,2500000]' '[2500000,2500000]'
    shift_edge north 0 '[0,2500000]' '[2500000,2500000]'
    [[ $(pick "$root/edges" "$root/first" west east north) == 'west east north' ]]
    [[ $(pick "$root/edges" "$root/first" west north) == '' ]]
    jq '.edges=.edges[1:]' "$root/edges/worker-west.json" > "$root/edge.tmp"
    mv "$root/edge.tmp" "$root/edges/worker-west.json"
    reject pick "$root/edges" "$root/first" west
)
# A resumed round takes finished regions from earlier runs of the same plan.
(
    source tools/actions.sh
    state=$root/reuse inbox=$root/reuse/inbox SOURCE=42 identity=$(jq -r .plan "$root/out/worker-west.json")
    mkdir -p "$inbox" "$root/arts"
    pack_chart() {
        local id=$1; shift
        (cd "$root/arts" && zip -q -j "$id.zip" "$@")
    }
    west=("$root/out/worker-west.json" "$root/out/0_0.osea")
    mapfile -t rest < <(jq -r '.tiles[].id' "$root/out/worker-east.json" "$root/out/worker-north.json")
    pack_chart 1 "${west[@]}"
    pack_chart 2 "$root/out/worker-east.json" "$root/out/worker-north.json" "${rest[@]/#/$root/out/}"
    jq '.plan="other"' "$root/out/worker-west.json" > "$root/arts/worker-west.json"
    pack_chart 3 "$root/arts/worker-west.json" "$root/out/0_0.osea"
    digest_of() { hash_file "$root/arts/$1.zip"; }
    jq -n --arg repo "$repo" '
        {head_branch:"main",head_repository:{full_name:$repo},path:".github/workflows/regional.yml",
         display_title:"Coastal regions from 42",actor:{login:"github-actions[bot]"},
         triggering_actor:{login:"github-actions[bot]"}} as $run |
        [{workflow_runs:[$run+{id:7},$run+{id:9},$run+{id:8}]},
         {workflow_runs:[$run+{id:10,display_title:"Coastal regions from 41"},$run+{id:11,head_branch:"other"},
           $run+{id:12,actor:{login:"someone"}},$run+{id:13,triggering_actor:{login:"someone"}}]}]
    ' > "$root/arts/runs"
    api() {
        case $1 in
            actions/workflows/regional.yml/runs\?*) cat "$root/arts/runs" ;;
            actions/artifacts/*/zip) local id=${1#*artifacts/}; echo "$id" >> "$state/fetched"; cat "$root/arts/${id%/zip}.zip" ;;
            *) return 1 ;;
        esac
    }
    artifacts() {
        local id
        case $1 in 9) id=3 ;; 8) id=2 ;; 7) id=1 ;; *) return 1 ;; esac
        jq -n --argjson id "$id" --arg d "sha256:$(digest_of "$id")" '{"chart-x":{id:$id,digest:$d},"cells-europe-x":{id:99}}'
    }
    fresh() { rm -rf "$inbox"; mkdir "$inbox"; : > "$state/waiting"; : > "$state/fetched"; echo "$1" > "$state/scheduled"; }
    fresh '{"done":{}}'
    [[ $(reuse_charts) == 'Reused 3 regions from earlier rounds' ]]
    [[ $(sort "$state/waiting" | paste -sd' ') == 'east north west' ]]
    [[ $(paste -sd' ' "$state/fetched") == '3/zip 2/zip 1/zip' ]]
    cmp "$inbox/worker-west.json" "$root/out/worker-west.json"
    "$exe" batch "$plan" "$inbox" "$root/reused" - west east north
    cmp "$root/reused/catalog.json" "$root/first/catalog.json"
    # Keep an unpublished member of a group whose first region is done.
    fresh '{"done":{"east":true,"west":true}}'
    [[ $(reuse_charts) == 'Reused 1 regions from earlier rounds' && $(cat "$state/waiting") == north ]]
    [[ ! -e $inbox/worker-east.json && ! -e $inbox/0_0.osea ]]
    # Skip anything that is gone or damaged, and keep the rest.
    sleep() { :; }
    count_of() { reuse_charts 2>/dev/null | tail -1; }
    jq '.[0].workflow_runs+=[.[0].workflow_runs[0]+{id:14}]' "$root/arts/runs" > "$root/arts/runs.tmp"
    cp "$root/arts/runs" "$root/arts/runs.good"
    mv "$root/arts/runs.tmp" "$root/arts/runs"
    fresh '{"done":{}}'
    [[ $(count_of) == 'Reused 3 regions from earlier rounds' ]]
    mv "$root/arts/runs.good" "$root/arts/runs"
    cp "$root/arts/2.zip" "$root/arts/2.good"
    damaged() {
        fresh '{"done":{}}'
        [[ $(count_of) == "$1" && $(cat "$state/waiting") == west ]]
        [[ $(jq -c .done "$state/scheduled") == '{"west":true}' ]]
        [[ $(find "$inbox" -type f | wc -l) == 2 && -z $(find "$state" -name 'unpack.*' -o -name 'reuse.????????') ]]
    }
    digest_of() { if [[ $1 == 2 ]]; then hash_file "$root/arts/2.good"; else hash_file "$root/arts/$1.zip"; fi; }
    echo damaged >> "$root/arts/2.zip"
    damaged 'Reused 1 regions from earlier rounds'
    rm "$root/arts/2.zip"
    damaged 'Reused 1 regions from earlier rounds'
    digest_of() { hash_file "$root/arts/$1.zip"; }
    pack_chart 2 "$root/out/worker-east.json" "$root/out/worker-north.json"
    damaged 'Reused 1 regions from earlier rounds'
    cp "$root/arts/2.good" "$root/arts/2.zip"
    fresh '{"done":{}}'
    [[ $(reuse_charts 1) == 'Reused 0 regions from earlier rounds' && $(wc -l < "$state/fetched") == 1 ]]
    # Another recent producer of the same plan is as good. One with a
    # different plan is left after its first region, an old one untouched.
    recent=$(date -u +%Y-%m-%dT%H:%M:%SZ)
    jq --arg now "$recent" '.[0].workflow_runs |= [
        .[0]+{display_title:"Coastal regions from 40",created_at:$now},
        .[2]+{display_title:"Coastal regions from 40",created_at:$now},
        .[1]+{display_title:"Coastal regions from 41",created_at:$now},
        .[1]+{id:6,display_title:"Coastal regions from 41",created_at:$now},
        .[0]+{id:5,display_title:"Coastal regions from 39",created_at:"2020-01-01T00:00:00Z"}]' \
        "$root/arts/runs" > "$root/arts/runs.tmp"
    mv "$root/arts/runs.tmp" "$root/arts/runs"
    fresh '{"done":{},"inputs":["a","unused"]}'
    [[ $(reuse_charts) == 'Reused 3 regions from earlier rounds' ]]
    [[ $(paste -sd' ' "$state/fetched") == '3/zip 2/zip 1/zip' ]]
    needed_inputs
    [[ $(jq -c .inputs "$state/scheduled") == '[]' ]]
    fresh '{"done":{"west":true},"inputs":["a","unused"]}'
    needed_inputs
    [[ $(jq -c .inputs "$state/scheduled") == '["a"]' ]]
)
"$exe" batch "$plan" "$root/out" "$root/subset" - west
# The build can start with a partial set, but it cannot remove a published
# chart even if it recovers more cells elsewhere.
jq '{sourceCellCount:(.tiles|length),sourceRegions:(.tiles|map({key:.id,value:.region})|from_entries)}' \
    "$root/subset/catalog.json" > "$root/public"
check_coverage "$root/public" "$root/first/catalog.json"
check_coverage "$root/public" "$root/subset/catalog.json"
jq 'del(.tiles[0])' "$root/subset/catalog.json" > "$root/no-cells"
reject check_coverage "$root/public" "$root/no-cells"
jq --slurpfile a "$root/subset/catalog.json" '.tiles |= map(select(.id!=$a[0].tiles[0].id))' \
    "$root/first/catalog.json" > "$root/other"
reject check_coverage "$root/public" "$root/other"
jq '.sourceCellCount+=1' "$root/public" > "$root/bad-public"
reject check_coverage "$root/bad-public" "$root/first/catalog.json"
(
    source tools/actions.sh
    state=$root/resume
    mkdir -p "$state/prior" "$state/assets"
    echo '{"catalog.json":{}}' > "$state/assets/$public_tag"
    open_release() { [[ $1 == "$public_tag" && $2 == read ]]; }
    download_asset() { cp "$root/public" "$3"; }
    dispatch() { [[ $1 == bands && $2 == '{}' ]] && echo "$1" >> "$state/events"; }
    echo '{"0":[[0,1]]}' > "$config/coverage.json"
    cp "$root/other" "$state/prior/catalog.json"
    watch_public_coverage
    publish_recovered_coverage
    [[ ! -e $state/events && -f $state/await-coverage ]]
    cp "$root/first/catalog.json" "$state/prior/catalog.json"
    publish_recovered_coverage
    publish_recovered_coverage
    watch_public_coverage
    [[ $(cat "$state/events") == bands && ! -e $state/await-coverage ]]
    # An expanded frozen floor cannot trigger an early partial repack.
    rm "$state/events"
    echo '{"0":[[0,2]]}' > "$config/coverage.json"
    watch_public_coverage
    publish_recovered_coverage
    [[ ! -e $state/events && -f $state/await-coverage ]]
    # Before the first catalog, handle both a missing release and a
    # release containing staged immutable assets but no catalog pointer.
    echo '{"0":[[0,1]]}' > "$config/coverage.json"
    echo '{}' > "$state/assets/$public_tag"
    for stage in missing staged; do
        open_release() { [[ $stage == staged ]]; }
        rm -f "$state/events"
        cp "$root/subset/catalog.json" "$state/prior/catalog.json"
        watch_public_coverage
        publish_recovered_coverage
        [[ ! -e $state/events && -f $state/await-coverage ]]
        cp "$root/first/catalog.json" "$state/prior/catalog.json"
        publish_recovered_coverage
        publish_recovered_coverage
        [[ $(cat "$state/events") == bands && ! -e $state/await-coverage ]]
    done
)
"$exe" remaining "$plan" "$root/first/catalog.json" > "$root/work"
expect '.missingTiles==0 and .inputs==[] and (.done|length)==3' "$root/work"
"$exe" remaining "$plan" "$root/subset/catalog.json" > "$root/work"
expect '.missingTiles==3 and .gaps=={east:1,north:2} and .done=={west:true} and .inputs==["a"]' "$root/work"
# A new source day refreshes covered regions too. Missing areas come first.
jq '.jobs.north.inputs=["z"] | .jobs.east.inputs=["z"] | .sources.z="new"' "$plan" > "$root/new-plan"
"$exe" remaining "$root/new-plan" "$root/subset/catalog.json" > "$root/work"
expect '.done=={} and .missingTiles==3 and .priorityInputs==1 and .inputs==["z","a"]' "$root/work"
"$exe" remaining "$root/new-plan" "$root/first/catalog.json" > "$root/work"
expect '.done=={} and .missingTiles==0 and .inputs==["z","a"]' "$root/work"
# Here the extract with the larger region came first. The cost of a region is
# the size of its previous charts. The size of an extract counts as well.
jq -e --slurpfile live "$root/first/catalog.json" '.costs==($live[0].tiles |
    group_by(.region)|map({key:.[0].region[6:],value:(map(.length)|add)})|from_entries)' "$root/work" >/dev/null
jq -cS 'del(.generation) | .sourceInventory={a:{bytes:1000000000},z:{bytes:900000000}}' "$root/first/catalog.json" > "$root/body"
jq -cS --arg h "$(hash_file "$root/body")" '.generation=$h' "$root/body" > "$root/sized"
"$exe" remaining "$root/new-plan" "$root/sized" > "$root/work"
expect '.inputs==["a","z"]' "$root/work"
# Both sources of a two-cell gap precede an earlier one-cell gap. A
# second gap depending on z breaks its tie with the other shared input.
jq '.jobs.north.inputs=["y","z"] | .jobs.east.inputs=["a","z"] |
    .jobs.west.inputs=["b"] | .sources += {b:"next",y:"next",z:"next"}' "$plan" > "$root/ranked"
"$exe" remaining "$root/ranked" "$root/subset/catalog.json" > "$root/work"
expect '.missingTiles==3 and .priorityInputs==3 and .inputs==["z","y","a","b"]' "$root/work"
"$exe" batch "$plan" "$root/out" "$root/same" "$root/first" west > "$root/delta"
expect '.reusedTiles==4 and .changedTiles==0' "$root/delta"
[[ $("$exe" unchanged "$root/first/catalog.json" "$root/same/catalog.json") == yes ]]
[[ -z $(find "$root/same" -name '*.pack') ]]
cp "$root/out/worker-west.json" "$root/good"
jq 'del(.report.mappedSource)' "$root/good" > "$root/out/worker-west.json"
reject "$exe" batch "$plan" "$root/out" "$root/bad" "$root/first" west
jq '.edges[5][3]=("f"*64)' "$root/good" > "$root/out/worker-west.json"
reject "$exe" batch "$plan" "$root/out" "$root/bad" "$root/first" west
jq '.tiles=[]' "$root/good" > "$root/out/worker-west.json"
reject "$exe" batch "$plan" "$root/out" "$root/bad" "$root/first" west
cp "$root/good" "$root/out/worker-west.json"
printf x >> "$root/out/0_0.osea"
reject "$exe" batch "$plan" "$root/out" "$root/bad" - west
# Same dated URL with changed source bytes must fail, even on a single region.
build rename
reject "$exe" batch "$plan" "$root/out" "$root/bad" "$root/first" west
sed -i 's/"a":"test"/"a":"next"/' "$plan"
build rename
"$exe" batch "$plan" "$root/out" "$root/next" "$root/first" east > "$root/delta"
expect '.reusedTiles==3 and .changedTiles==1' "$root/delta"
expect 'any(.assets[];has("unused")) and (.sources["coast-west"].revisions.a.url=="test")' "$root/next/catalog.json"
# Use the real publisher with tag-scoped paginated API responses.
source tests/mock-releases.sh
[[ $catalog_tag == tiles-europe-build-v7 ]]
expect 'all(.assets|to_entries[]|select(.key|endswith(".preservation.json"));
    .value.url|contains("/tiles-europe-build-v7/"))' "$root/first/catalog.json"
expect '([.tiles[].url|split("/")[-2]]|unique)==["tiles-europe-build-v7-e0","tiles-europe-build-v7-w15"]' "$root/first/catalog.json"
"$exe" repack "$root/first" "$root/regrouped"
"$exe" audit "$root/regrouped"
[[ $("$exe" unchanged "$root/first/catalog.json" "$root/regrouped/catalog.json") == yes ]]
"$exe" remaining "$plan" - > "$root/initial"
expect '.done=={} and .missingTiles>0' "$root/initial"
baseline
[[ ! -e $state/catalog.json ]]
promote "$root/regrouped"
[[ $(find "$remote/$catalog_tag" -name '*catalog.json' | wc -l) == 2 ]]
[[ $(find "$remote/$build_tag" -name '*.preservation.json' | wc -l) == 1 ]]
[[ $(find "$remote" -name '*.pack' | wc -l) == 2 ]]
cmp "$remote/$catalog_tag/catalog.json" "$root/first/catalog.json"
state=$root/restart
baseline
rm "$root/uploads"
promote "$root/same"
[[ ! -e $root/uploads ]]
promote "$root/next"
[[ $(grep -c '\.pack$' "$root/uploads") == 1 ]]
[[ $(tail -1 "$root/uploads") == "$catalog_tag/catalog.json" ]]
cmp "$remote/$catalog_tag/catalog.json" "$root/next/catalog.json"
fetch() {
    local path=${1#https://github.com/"$repo"/releases/download/}
    echo "$path" >> "$remote/fetches"
    cp "$remote/$path" "$2"
}
install_tiles "$root/cache"
"$exe" audit "$root/cache"
install_tiles "$root/packs" packs
[[ -z $(find "$root/packs" -name '*.preservation.json') ]]
echo 'broken' > "$(find "$remote/tiles-europe-build-v7-w15" -name '*.pack' -print -quit)"
reject install_tiles "$root/broken"
[[ ! -e $root/broken/catalog.json ]]
printf '{' > "$remote/$catalog_tag/catalog.json"
rm "$remote/fetches"
reject install_tiles "$root/cache"
[[ $(cat "$remote/fetches") == "$catalog_tag/catalog.json" ]]
cmp "$root/cache/catalog.json" "$root/next/catalog.json"

# A thousand unrelated assets in one area block that area alone.
cp "$state/live" "$state/next"
east=tiles-europe-build-v7-e0
west=tiles-europe-build-v7-w15
jq -n 'reduce range(1000) as $n ({}; .["custom-"+($n|tostring)]={id:$n})' > "$state/assets/$east"
[[ $(projected_count "$east") -gt 1000 && $(projected_count "$west") == 1 ]]
# Model an inventory that remains full after a refresh.
( inventory() { :; }; reject reserve "$east"; reserve "$west" )

# At capacity, retire only unreferenced, hash-named depth companions.
(
    state=$root/depth-retention
    mkdir -p "$state/assets"
    live=$(printf '%064d.depth' 1)
    next=$(printf '%064d.depth' 2)
    stale=$(printf '%064d.depth' 3)
    jq -n --arg k "$live" '{regional:{($k):{}}}' > "$state/live"
    jq -n --arg k "$next" '{regional:{($k):{}}}' > "$state/next"
    jq -n --arg a "$live" --arg b "$next" --arg c "$stale" '
        reduce range(846) as $i ({}; .["custom-"+($i|tostring)]={id:$i}) |
        . + {($a):{id:901},($b):{id:902},($c):{id:903},"custom.depth":{id:904}}
    ' > "$state/assets/regional"
    api() { echo "$@" >> "$state/deleted"; }
    inventory() {
        [[ $1 == regional && $(cat "$state/deleted") == "releases/assets/903 --method DELETE" ]]
        jq --arg k "$stale" 'del(.[$k])' "$state/assets/$1" > "$state/refresh"
        mv "$state/refresh" "$state/assets/$1"
    }
    sleep() { :; }
    reserve regional
    [[ $(projected_count regional) == 849 ]]
    [[ $(cat "$state/deleted") == "releases/assets/903 --method DELETE" ]]
)

# A valid generation digest cannot authorize an obsolete policy or missing evidence.
mkdir "$root/invalid"
cp "$root/first/"*.{pack,preservation.json} "$root/invalid/"
for change in '.mapping=3' '.scamin=5' '.bindingIndex="stale"' 'del(.sourceOrder)' \
              '(.assets[].url,.tiles[].url) |= sub("tiles-europe-build-v7"; "tiles-europe-build-v7-staging")' \
              '(.assets[].url,.tiles[].url) |= sub("tiles-europe-build-v7-e0"; "tiles-europe-preview-n0-e0")' \
              '(.assets[].url,.tiles[].url) |= sub("tiles-europe-build-v7-e0"; "tiles-europe-v6-n0-e0")' \
              '(.assets[].url) |= sub("tiles-europe-build-v7/"; "tiles-europe-evidence/")' \
              '.tiles[0].url="https://example.org"' 'del(.sourceInventory)' 'del(.tiles[0].seams)'; do
    jq -cS "del(.generation) | $change" "$root/first/catalog.json" > "$root/body"
    jq -cS --arg h "$(hash_file "$root/body")" '.generation=$h' "$root/body" > "$root/invalid/catalog.json"
    reject "$exe" validate "$root/invalid/catalog.json"
    reject "$exe" batch "$plan" "$root/out" "$root/bad" "$root/invalid" east
done
jq 'del(.translationSha256)' "$plan" > "$root/stale"
reject "$exe" batch "$root/stale" "$root/out" "$root/bad" - east

# A delayed country retry cannot roll back a newer public catalog.
echo '{"tiles":[]}' > "$root/floor"
echo '{"sourceInventory":{"a":{"date":"2026-01-01T00:00:00Z"}}}' > "$root/jan"
echo '{"sourceInventory":{"a":{"date":"2026-02-01T00:00:00Z"}}}' > "$root/feb"
check_country_dates "$root/floor" "$root/jan"
check_country_dates "$root/jan" "$root/feb"
check_country_dates "$root/feb" "$root/feb"
reject check_country_dates "$root/feb" "$root/jan"
reject check_country_dates "$root/jan" "$root/floor"

# Pacific attempts send only failed downloads to fresh runners.
(
    pages=$root/pacific-pages
    gh() {
        [[ $1 == api && $2 == repos/example/fork/actions/runs/7/artifacts?per_page=100 && $3 == --paginate && $4 == --slurp ]] &&
            cat "$pages"
    }
    sleep() { :; }
    export -f gh sleep
    export pages GITHUB_REPOSITORY=example/fork GITHUB_RUN_ID=7 GITHUB_OUTPUT=$root/pacific-output
    # Artifacts are uploaded in argument order.
    listing() {
        jq -n --args '[{artifacts:[$ARGS.positional | to_entries[] |
            {name:.value,expired:false,created_at:("2026-12-20T10:00:0\(.key)Z")}]}]' "$@" > "$pages"
    }
    retries() { : > "$GITHUB_OUTPUT"; SOURCES=$1 bash tools/pacific.sh japan retries "$2" && cat "$GITHUB_OUTPUT"; }
    listing japan-pbf-kanto japan-retry-1-tohoku australia-retry-1-kyushu japan-pbf-kyushu
    [[ $(retries '["kanto","kyushu","tohoku"]' 1) == 'retry=["tohoku"]' ]]
    # A rerun's routed output wins over its earlier failure marker, and a
    # failure after a rerun regenerated the plan wins over an older output.
    listing japan-pbf-kanto japan-retry-1-tohoku japan-pbf-tohoku
    [[ $(retries '["kanto","tohoku"]' 1) == 'retry=[]' ]]
    listing japan-pbf-tohoku japan-retry-1-tohoku
    [[ $(retries '["tohoku"]' 1) == 'retry=["tohoku"]' ]]
    # A missing result, or a marker from another country or attempt, is never a success.
    listing japan-pbf-kanto
    reject retries '["kanto","tohoku"]' 1
    listing australia-retry-1-tohoku
    reject retries '["tohoku"]' 1
    listing japan-retry-1-tohoku
    reject retries '["tohoku"]' 2
)
# The producer plan records the generator code. A code change gives a new
# plan identity, and a resume keeps the producer's own.
(
    export OSEA_CONFIG=$PWD/config
    one=$(printf '%064d' 1) two=$(printf '%064d' 2)
    OSEA_GENERATOR_SHA256=$one env -u GITHUB_OUTPUT "$exe" plan "$root/code1" "$root/code1-regions" >/dev/null
    OSEA_GENERATOR_SHA256=$two env -u GITHUB_OUTPUT "$exe" plan "$root/code2" "$root/code2-regions" >/dev/null
    jq -e --arg c "$one" '.generatorSha256==$c' "$root/code1-regions" >/dev/null
    [[ $(hash_file "$root/code1-regions") != $(hash_file "$root/code2-regions") ]]
    "$exe" regions "$root/code1" "$root/resumed" >/dev/null
    cmp "$root/code1-regions" "$root/resumed"
    reject env -u GITHUB_OUTPUT OSEA_GENERATOR_SHA256=bad "$exe" plan "$root/bad" "$root/bad-regions"
    [[ $(bash tools/generator-digest.sh) =~ ^[0-9a-f]{64}$ ]]
)
