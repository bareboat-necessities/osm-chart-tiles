#!/usr/bin/env bash
# Copyright (c) 2026 Mikhail Grushinskiy
# Run a command while later steps of the same job continue, then collect it.
# usage: background.sh start command... | background.sh wait
set -euo pipefail
state=${RUNNER_TEMP:?}/background
case "$1" in
start)
    mkdir "$state"
    # The step ends only when nothing holds its output, so use files.
    nohup bash -c 'status=0; "$@" || status=$?; echo "$status" > "$0/part"; mv "$0/part" "$0/status"' \
        "$state" "${@:2}" > "$state/log" 2>&1 < /dev/null &
    echo $! > "$state/pid"
    ;;
wait)
    pid=$(cat "$state/pid")
    while [[ ! -e $state/status ]]; do
        # Look once more, because it can finish between the two checks.
        if ! kill -0 "$pid" 2>/dev/null && [[ ! -e $state/status ]]; then
            cat "$state/log"
            echo "The background command was killed" >&2
            exit 1
        fi
        sleep 0.2
    done
    cat "$state/log"
    status=$(cat "$state/status")
    rm -r "$state"
    exit "$status"
    ;;
*) echo 'Expected start or wait' >&2; exit 1 ;;
esac
