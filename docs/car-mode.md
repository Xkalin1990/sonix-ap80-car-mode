# AP80 Pro Max — Car Mode (2.1.2-car.2)

This branch adds a dedicated, high-contrast, touch-first playback view to the
AP80 Pro Max's 360×640 UI. It is based on upstream release ap80-v2.1.2.
It changes the SD-card player only; it does not modify the bootloader, stock
HiBy firmware, display driver, or create a UPT flashing file.

## Controls

- Open the top quick panel and tap the car icon to enter or exit Car Mode.
  Long press enters Car Mode without toggling it off. The tile is highlighted
  when active, in both quick-panel styles.
- The quick panel places a Car Mode tile among the first eight slots when
  upgrading an existing layout; displaced controls remain available in Edit.
- The mode shows 104 px cover art, track title/artist, playback position,
  Bluetooth status (including the connected device name), and three large
  previous/play-pause/next touch targets. The progress indicator is read-only
  to avoid accidental seeking, and transport controls dim when no track is
  loaded.
- Stay on (enabled by default) is saved separately. It prevents display
  auto-off while the Car Mode page is active (which also defers idle
  auto-power-off until the screen is turned off or Car Mode is exited; the
  explicit power button and fixed power-off timer still work). Exiting
  releases the hold and restores the previous page.
- Do not operate the screen while driving; use the physical or car stereo
  controls instead.

## Build and verification

From the repository root:
```sh
cd sonix-player
make -j2 host
make test
bash tests/run.sh
bash tests/car_mode_smoke.sh
```

The simulator checks both quick-panel styles, first-row migration, long press
and subsequent tap, the stay-on preference and independent screen hold, and
restoration of the normal player. It does not emulate physical power keys,
Bluetooth hardware or the display controller.

The AP80 device build uses the upstream cross toolchain and packaging workflow.
See [ap80/BUILD.md](../ap80/BUILD.md). The Car Mode workflow verifies the native
simulator before cross-compiling, checks MIPS architecture and the glibc ABI,
and produces an SD-card ZIP and SHA-256 digest. Until a build succeeds and
hardware testing is completed, treat it as experimental. This branch disables
upstream automatic SD-card updates so they cannot silently replace Car Mode.

For an AP80 with the original Sonix boot menu already installed, back up the
SD card's sonix folder before using a verified SD-card package. Leave the
original bootloader and firmware alone. To revert, restore the backup.

![Car Mode simulator at native AP80 resolution](car-mode-simulator.png)
