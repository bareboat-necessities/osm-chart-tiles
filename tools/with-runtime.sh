#!/usr/bin/env bash
# Copyright (c) 2026 Mikhail Grushinskiy
# Install the native runtime while a download runs. Both only wait for the
# network, and a machine needs about 20 seconds for the packages.
# usage: with-runtime.sh command...
set -euo pipefail
log=$(mktemp)
trap 'rm "$log"' EXIT
bash tools/native-runtime.sh > "$log" 2>&1 &
runtime=$!
status=0
"$@" || status=$?
ready=0
wait "$runtime" || ready=$?
cat "$log"
if ((ready)); then echo "The native runtime could not be installed" >&2; exit "$ready"; fi
exit "$status"
