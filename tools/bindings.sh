#!/usr/bin/env bash
# Copyright (c) 2026 Mikhail Grushinskiy
set -euo pipefail
tmp=$(mktemp -d)
trap 'rm -r "$tmp"' EXIT
mapfile -t files < <(unzip -Z1 "$1" | grep -Ei '2\.1\.0.*\.xml$')
[[ ${#files[@]} == 1 ]]
unzip -p "$1" "${files[0]}" > "$tmp/catalogue.xml"
sha256sum "$tmp/catalogue.xml" >&2
"${OSEA_TRANSLATE:-./osea-translate}" bindings "$tmp/catalogue.xml"
