#!/usr/bin/env bash
# Run the actual LVGL player in SDL's headless video driver.
set -euo pipefail
repo="$(cd "$(dirname "$0")/../.." && pwd)"
work="$(mktemp -d)"
pid=
cleanup() {
    if [ -n "$pid" ]; then kill -TERM "$pid" 2>/dev/null || true; wait "$pid" 2>/dev/null || true; fi
    rm -rf "$work"
}
trap cleanup EXIT
mkdir -p "$work/card/.local" "$work/usr/resource/sonix"
cp -r "$repo/sonix-packer/assets/R3PII/usr/resource/sonix/." "$work/usr/resource/sonix/"
cp -r "$repo/ap80/sdcard/sonix-resource-overlay/." "$work/usr/resource/sonix/"
cd "$work"
cat > device.ini <<'INI'
[ui]
language = English
[clock]
configured = 1
utc_offset_minutes = 0
INI
cat > alsa.conf <<'ALSA'
pcm.!default { type null }
ctl.!default { type hw card 0 }
ALSA
export SDL_VIDEODRIVER=dummy SDL_RENDER_DRIVER=software SDL_AUDIODRIVER=dummy
export ALSA_CONFIG_PATH="$work/alsa.conf"
export SONIX_CONFIG="$work/device.ini" SONIX_PANEL=360x640 SONIX_SD_ROOT="$work/card"
export SONIX_LANG_DIR="$work/usr/resource/sonix/language"
export SONIX_TEST_SCREEN=car_smoke
"$repo/sonix-player/sonix_player_host" > smoke.log 2>&1 &
pid=$!
for i in $(seq 1 40); do
    if grep -q 'CARTEST: origin player restored; screen hold released OK' smoke.log; then
        grep 'CARTEST:' smoke.log
        grep -q 'CARTEST: first-row migration + normal and glass quickpanel toggles OK' smoke.log
        grep -q 'CARTEST: stay toggle, persistence and independent power hold OK' smoke.log
        exit 0
    fi
    if ! kill -0 "$pid" 2>/dev/null; then break; fi
    sleep 1
done
cat smoke.log >&2
exit 1
