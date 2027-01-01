#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Fetch exact public gpSP source. Keep independent frontend/worker executable.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
repo="$(cd "$here/../.." && pwd)"
rev=e887ade1761fbd7622ad0f41e7966741b8e7e8ba
mode="${1:-host}"
work="$here/build-$mode"
mkdir -p "$work"
if [ ! -d "$work/gpsp/.git" ]; then
  git init -q "$work/gpsp"
  git -C "$work/gpsp" remote add origin https://github.com/libretro/gpsp.git
  git -C "$work/gpsp" fetch --depth=1 origin "$rev"
  git -C "$work/gpsp" checkout -q --detach FETCH_HEAD
fi
test "$(git -C "$work/gpsp" rev-parse HEAD)" = "$rev"
if [ "$mode" = target ]; then
  prefix="${GBA_CROSS_PREFIX:-$repo/sonix-player/rockbox-toolchain/bin/mipsel-rockbox-linux-gnu-}"
  platform=mips32
  cc="${prefix}gcc"; ar="${prefix}ar"
  extra=(-static -no-pie -march=mips32r2 -mhard-float)
elif [ "$mode" = host ]; then
  platform=unix; cc="${CC:-gcc}"; ar="${AR:-ar}"; extra=()
else echo "Usage: $0 host|target" >&2; exit 2
fi
# gpSP supports incremental disk paging for large raw cartridges. Limit its
# allocated ROM pages to 6 MiB and translation caches to 2.375 MiB; AP80 has 64 MB.
cd "$work/gpsp"
CFLAGS="-DROM_BUFFER_SIZE=6 -DSMALL_TRANSLATION_CACHE" make -j"${JOBS:-2}" platform="$platform" \
  CC="$cc" AR="$ar" STATIC_LINKING=1 TARGET=libgpsp.a MMAP_JIT_CACHE=1
"$cc" -O2 -Wall -Wextra -Werror "${extra[@]}" -Ilibretro/libretro-common/include \
  "$here/gba_worker.c" libgpsp.a -lm -lpthread -o "$work/sonix-gba"
cp COPYING "$work/GPSP-LICENSE.txt"
cp bios/README.md "$work/GPSP-BIOS-README.md"
printf 'gpSP source %s\n' "$rev" > "$work/GPSP-SOURCE.txt"
# GPL distribution: exact upstream source, including the open BIOS source,
# and our independent frontend. No proprietary Nintendo BIOS or games.
if [ "$mode" = target ]; then
  git archive --format=tar.gz -o "$work/gpsp-source.tar.gz" "$rev"
fi
