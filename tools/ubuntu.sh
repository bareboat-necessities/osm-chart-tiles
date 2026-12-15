#!/bin/bash
# The native CI jobs use only Ubuntu packages. A runner may have unrelated
# third-party feeds whose outages should not stop routing an entire region.
set -euo pipefail
ubuntu_apt() {
    local source=/etc/apt/sources.list.d/ubuntu.sources
    if [[ ! -s $source ]]; then source=/etc/apt/sources.list; fi
    sudo apt-get -o Dir::Etc::sourcelist="$source" -o Dir::Etc::sourceparts=- \
        -o APT::Get::List-Cleanup=false -o Acquire::Retries=3 "$@"
}
