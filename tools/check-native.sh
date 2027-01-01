#!/usr/bin/env bash
# Copyright (c) 2026 Mikhail Grushinskiy
# Check the executable header before ldd, tests or generation can run it.
set -euo pipefail
export LC_ALL=C
host=$(uname -m)
deb=$(dpkg --print-architecture)
case "$RUNNER_ARCH/$host/$deb" in
    X64/x86_64/amd64) expected="Advanced Micro Devices X86-64" ;;
    ARM64/aarch64/arm64) expected="AArch64" ;;
    *) echo "Mismatched runner, kernel and package architecture: $RUNNER_ARCH/$host/$deb" >&2; exit 1 ;;
esac
for program in "$@"; do
    actual=$(readelf -h "$program" | sed -n 's/^ *Machine: *//p')
    echo "Runner $RUNNER_ARCH, kernel $host, packages $deb, $program ELF $actual"
    [[ $actual == "$expected" ]] || { echo "Refusing foreign executable $program" >&2; exit 1; }
done
