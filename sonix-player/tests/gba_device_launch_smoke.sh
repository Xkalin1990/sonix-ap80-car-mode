#!/usr/bin/env bash
# Test non-HOST_BUILD launch path against actual host-built gpSP worker.
set -euo pipefail
cd "$(dirname "$0")/.."
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
cp ../ap80/gba/build-host/sonix-gba "$work/"
python3 ../ap80/gba/smoke.py --make-rom "$work/synthetic.gba"
mkdir -p "$work/Games"
"${CC:-cc}" -O2 -Wall -Wextra -I. -ffunction-sections -fdata-sections \
    tests/test_gba_launch.c src/system/gearboy/gbaworker.c src/system/device/sonixpkg.c \
    -Wl,--gc-sections -Wl,--wrap=fopen -Wl,--wrap=readlink -o "$work/sonix_player"
"$work/sonix_player" "$work/synthetic.gba" "$work/Games/Saves"
