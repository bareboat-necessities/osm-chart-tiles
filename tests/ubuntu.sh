#!/usr/bin/env bash
# Copyright (c) 2026 Mikhail Grushinskiy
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

# The compiler and workers can have different package indexes. Only carry
# the runtime dependencies, then accept just the subset still current.
apt-cache() { echo '  Depends: libgdal34t64'; }
ubuntu_apt() {
    [[ $* == *'install -y --no-install-recommends libgdal34t64 libcairo2 libxml2' ]]
    if [[ $1 == --print-uris ]]; then
        printf "'https://example.org/archive' %s 4 SHA256:%s\n" gdal.deb "$sha" cairo.deb "$cairo"
    elif [[ $1 == -o ]]; then
        local pool=${2#Dir::Cache::archives=}
        cmp cache/gdal.deb "$pool/gdal.deb"
        [[ ! -e $pool/cairo.deb && ! -e $pool/unrelated.deb ]]
        touch installed
    else
        touch direct
    fi
}
cp cache/unrelated.deb cache/gdal.deb
cp cache/unrelated.deb cache/cairo.deb
cairo=$sha
mkdir bundle
ubuntu_package_manifest ubuntu_runtime_packages > runtime
seed_archives runtime cache bundle
[[ -e bundle/cairo.deb && -e bundle/gdal.deb && ! -e bundle/unrelated.deb ]]
cairo=$(printf next | sha256sum | cut -d' ' -f1)
TMPDIR=$root install_runtime bundle
install_runtime absent
[[ -e installed && -e direct ]]

# A worker unpacks the libraries of the compiler instead of installing them.
program=$(command -v jq)
dpkg-query() { echo 'libgeos 1'; }
printf 'fixture database' > proj.db
TMPDIR=$root bundle_runtime "$program" bundle.tar.zst proj.db
mkdir libraries
zstd -dcq bundle.tar.zst | tar -C libraries -x
cmp proj.db libraries/proj.db
[[ $(cat libraries/packages) == 'libgeos 1' ]]
[[ -f $(echo libraries/libjq.so.*) && ! -L $(echo libraries/libjq.so.*) ]]
if ls libraries | grep -E '^(libc|libm|ld-linux.*)\.so'; then exit 1; fi
[[ $(LD_LIBRARY_PATH=libraries ldd "$program" | grep -c ' libraries/') == $(ls libraries/*.so* | wc -l) ]]
