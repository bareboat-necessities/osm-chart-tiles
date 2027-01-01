#!/bin/bash
# Copyright (c) 2026 Mikhail Grushinskiy
# The native CI jobs use only Ubuntu packages. A runner may have unrelated
# third-party feeds whose outages should not stop routing an entire region.
set -euo pipefail
ubuntu_apt() {
    local source=/etc/apt/sources.list.d/ubuntu.sources
    if [[ ! -s $source ]]; then source=/etc/apt/sources.list; fi
    sudo apt-get -o Dir::Etc::sourcelist="$source" -o Dir::Etc::sourceparts=- \
        -o APT::Get::List-Cleanup=false -o Acquire::Retries=3 "$@"
}
ubuntu_build_packages() {
    ubuntu_apt "$@" install -y --no-install-recommends libssl-dev nlohmann-json3-dev libzstd-dev \
        libosmium2-dev libprotozero-dev libgeos-dev libgdal-dev libsqlite3-dev libexpat1-dev zlib1g-dev \
        libcairo2-dev libxml2-dev osmium-tool jq zstd fonts-dejavu-core python3-gdal libarchive-tools
}
ubuntu_runtime_packages() {
    local gdal
    gdal=$(apt-cache depends libgdal-dev | awk '/Depends: libgdal[0-9]/ {print $2}')
    ubuntu_apt "$@" install -y --no-install-recommends "${gdal:?missing GDAL runtime package}" libcairo2 libxml2
}
ubuntu_package_manifest() {
    "${1:-ubuntu_build_packages}" --print-uris -o Acquire::ForceHash=SHA256 |
        awk '$4 ~ /^SHA256:/ {print substr($4,8) "  " $2}' | LC_ALL=C sort
}
# The restored directory never becomes APT's archive directory. Only copy
# regular files matching a digest from this runner's current package indexes.
seed_archives() {
    local manifest=$1 cache=$2 archives=$3 digest file count=0
    while read -r digest file; do
        [[ $digest =~ ^[a-f0-9]{64}$ && $file =~ ^[a-z0-9][a-zA-Z0-9+.%_~-]*\.deb$ ]] || continue
        [[ -f $cache/$file && ! -L $cache/$file ]] || continue
        if printf '%s  %s\n' "$digest" "$cache/$file" | sha256sum --check --status; then
            cp "$cache/$file" "$archives/"
            count=$((count+1))
        fi
    done < "$manifest"
    echo "Reused $count verified Ubuntu packages"
}
# Pack the libraries of a program into one file, so that a worker does not
# install packages. The C library itself always comes from the worker, and the
# package versions identify the build in tools/cell-cache.sh.
bundle_runtime() {
    local program=$1 bundle=$2 proj_db=$3 dir
    dir=$(mktemp -d)
    ldd "$program" | awk '$2 == "=>" && $3 ~ /^\// {print $3}' |
        grep -vE '/(ld-linux[^/]*|lib(c|m|dl|rt|pthread|resolv|util))\.so' | xargs cp -Lt "$dir"
    # ldd finds libproj, but GDAL also needs its matching CRS database.
    cp "$proj_db" "$dir/proj.db"
    dpkg-query -W 'libgeos*' 'libgdal*' 'libzstd*' > "$dir/packages"
    tar -C "$dir" -c . | zstd -T0 -6 -q -f -o "$bundle"
    rm -r "$dir"
}
install_runtime() {
    local bundle=$1 archives
    if [[ ! -d $bundle ]]; then
        ubuntu_runtime_packages
        return
    fi
    # Resolve again on this worker. Newer package versions or a different
    # runner image may require a different subset than the compiler used.
    archives=$(mktemp -d)
    chmod 755 "$archives"
    ubuntu_package_manifest ubuntu_runtime_packages > "$archives/needed"
    seed_archives "$archives/needed" "$bundle" "$archives"
    ubuntu_runtime_packages -o Dir::Cache::archives="$archives"
}
