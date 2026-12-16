#!/usr/bin/env bash
source tools/ubuntu.sh
root=$(mktemp -d)
trap 'rm -r "$root"' EXIT
mkdir "$root/cache" "$root/archives"
cd "$root"
printf data > cache/ok_1%3a2.0+3_amd64.deb
printf old! > cache/stale.deb
printf data > cache/unrelated.deb
ln -s unrelated.deb cache/link.deb
sha=$(sha256sum cache/unrelated.deb | cut -d' ' -f1)
ubuntu_apt() {
    [[ $* == *'--print-uris -o Acquire::ForceHash=SHA256'* ]]
    printf "Reading package lists...\n"
    for file in ok_1%3a2.0+3_amd64.deb stale.deb link.deb missing.deb; do
        printf "'https://example.org/archive' %s 4 SHA256:%s\n" "$file" "$sha"
    done
}
ubuntu_package_manifest > manifest
[[ $(wc -l < manifest) == 4 ]]
seed_archives manifest cache archives
[[ $(ls -A archives) == ok_1%3a2.0+3_amd64.deb ]]
cmp cache/ok_1%3a2.0+3_amd64.deb archives/ok_1%3a2.0+3_amd64.deb
