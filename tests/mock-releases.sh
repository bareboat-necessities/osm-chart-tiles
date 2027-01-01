# Copyright (c) 2026 Mikhail Grushinskiy
# Local tag-scoped release API with paginated inventories.
state=$root/state
remote=$root/remote
mkdir -p "$state/prior" "$remote"
export GITHUB_SHA=fixture
sleep() { :; }
gh() { mock_gh "$@"; }
mock_gh() {
    local tag key name value id path
    if [[ $1 == release && $2 == upload ]]; then
        tag=$3
        shift 3
        while [[ $1 != --repo ]]; do
            key=${1##*/}
            if [[ -e $remote/$tag/$key ]]; then
                [[ ${4:-} == --clobber && $tag == "$catalog_tag" && $key =~ ^(catalog\.json|charts\.json\.zst)$ ]] || return 1
            fi
            cp "$1" "$remote/$tag/" || return 1
            echo "$tag/$key" >> "$root/uploads"
            shift
        done
        return
    fi
    [[ $1 == api ]] || return 1
    path=${2#repos/"$repo"/}
    case $path in
        releases/tags/*)
            tag=${path##*/}
            [[ -e $remote/$tag ]] || return 1
            stat -c%i "$remote/$tag" ;;
        releases)
            for value in "$@"; do
                if [[ $value == tag_name=* ]]; then tag=${value#tag_name=}; fi
            done
            mkdir "$remote/$tag" && stat -c%i "$remote/$tag" ;;
        releases/assets/*)
            id=${path##*/}
            name=$(find "$remote" -type f -inum "$id")
            if [[ $3 == --method && $4 == DELETE ]]; then rm "$name"; else cat "$name"; fi ;;
        releases/*/assets?per_page=100)
            [[ $3 == --paginate && $4 == --slurp ]] || return 1
            id=${path#releases/}
            tag=$(find "$remote" -type d -inum "${id%%/*}")
            for name in "$tag"/*; do
                [[ -f $name ]] || continue
                echo "${name##*/} $(hash_file "$name") $(stat -c'%s %i' "$name")"
            done | jq -Rn '[inputs|split(" ")|{name:.[0],state:"uploaded",digest:("sha256:"+.[1]),
                size:(.[2]|tonumber),id:(.[3]|tonumber)}] | [ .[:1], .[1:] ]' ;;
        *) return 1 ;;
    esac
}
