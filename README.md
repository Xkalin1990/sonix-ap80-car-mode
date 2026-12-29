# Sonix AP80 — Car Mode

An experimental, independent fork of [Fos4ity/sonix-ap80](https://github.com/Fos4ity/sonix-ap80),
based on the upstream **AP80 v2.1.2** release, for the **Hidizs AP80 Pro Max**.
It keeps the original Sonix player and adds a dedicated interface for use
when connected to a car stereo or mounted in a vehicle. It is not an official
Hidizs, HiBy, Rockbox or upstream Sonix release.

> **AP80 Pro Max only.** Not for the AP80, AP80 Pro, AP80 Pro-X or HiBy R1.
> The Car Mode branch has passed local simulator checks, but has not yet been
> validated on a physical AP80 Pro Max. Use at your own risk.

## What is different from the original?

| Feature | Upstream AP80 v2.1.2 | This fork |
|---|---|---|
| Playback screen | Standard Sonix now-playing layouts | Optional, dedicated Car Mode page |
| Playback controls | Standard-sized player controls | Large previous, play/pause and next touch targets (up to 188 px tall) |
| Album art and metadata | Normal player layout | Compact 104 px cover, track title and artist; read-only progress indicator |
| Quick panel | Standard set of shortcuts | Car Mode toggle in both normal and Glass styles; active-state highlight |
| Display timeout | Normal power-management settings | Independent, persistent **Stay on** toggle; released automatically when Car Mode exits |
| Exit Car Mode | Not applicable | Returns to the previous page or normal player |
| Updates | Upstream over-the-air SD-card updates | Manual SD-card updates from this fork; upstream automatic updates disabled to avoid overwriting Car Mode |

The underlying playback engine, library, streaming services, DSP, themes,
physical controls and original AP80 bootloader are retained. Car Mode does not
replace HiBy OS, modify the display driver, or require a new firmware flash.

## Car Mode preview

![Car Mode running in the actual PC simulator, native 360 by 640 resolution](docs/car-mode-simulator.png)

This is a screenshot of the implemented LVGL interface, not a conceptual
design. The demonstration artwork and metadata are illustrative.

## How to use it

1. Swipe down from the top of the screen to open the quick panel.
2. Tap the car icon to enter Car Mode; tap it again or use **Exit** to return.
3. Toggle **Stay on** to keep the display active while Car Mode is open.
   Your choice is saved. While the screen stays lit, idle auto-power-off is
   deferred; the explicit power button and fixed power-off timer continue to
   work.
4. Use the large playback controls or your car stereo's media controls.
   Do not interact with the screen while driving.

The Car Mode tile is placed among the first eight quick-panel slots on
upgrade. It can also be rearranged in the quick-panel editor.

## Download and installation

- [Car Mode releases](https://github.com/Xkalin1990/sonix-ap80-car-mode/releases)
- [Build and test status](https://github.com/Xkalin1990/sonix-ap80-car-mode/actions)
- [Development branch](https://github.com/Xkalin1990/sonix-ap80-car-mode/tree/car-mode)

The automated workflow publishes an **experimental pre-release** only after
the simulator tests, MIPS target build and glibc ABI checks pass. The intended
asset is `sonix-ap80-car-mode-sdcard.zip`, accompanied by a SHA-256 checksum.
If no release is listed, there is not yet a verified installation package.

For an AP80 Pro Max that **already has a working Sonix boot menu**:

1. Back up the SD card's `sonix` folder and `sonix.sh`.
2. Download the ZIP from this fork's releases and verify its checksum.
3. Unzip the package to the SD card root, replacing the supplied Sonix files.
   Your music, settings and personal streaming files are not included in the
   package.
4. Reinsert the card and choose Sonix. To revert, restore your backup.

**Do not flash an UPT file for this Car Mode update.** If your device has never
run Sonix, see the [original AP80 project](https://github.com/Fos4ity/sonix-ap80)
for its separate initial installation instructions and risks.

## Development and credits

- [Car Mode technical notes and verification](docs/car-mode.md)
- [Upstream AP80 README (preserved)](README.upstream.md)
- [Upstream AP80 build instructions](ap80/BUILD.md)
- [Original Sonix feature list](FEATURES.md)

Car Mode source is distributed under the same GPL-3.0-or-later licence as the
upstream project. All credit for the original Sonix player goes to
[Tartarus6/sonix-player](https://github.com/Tartarus6/sonix-player) and the
original AP80 port to [Fos4ity](https://github.com/Fos4ity/sonix-ap80).

## Experimental LocalSend receiver

The separate `localsend-receiver` branch adds **receive-only** LocalSend v2.2
support for the AP80 Pro Max. It does not install the full desktop/mobile app.

- Swipe down for the LocalSend download-arrow tile (present in both control
  centre styles, among the first eight shortcuts on first upgrade). Tap to
  start listening, tap again to stop; hold to open settings without starting.
- Alternatively open **Wireless > LocalSend**. Choose an existing folder on
  the SD card or use the default **Music/Incoming**, created on start.
  The choice is remembered. Create other folders in the built-in file manager.
- Both devices must be on the same trusted Wi-Fi. Send from the official
  LocalSend app, choose **AP80 Pro Max**, then accept or decline on the player.
  Optional PIN verification is available before starting the receiver.
- Transfers use HTTPS, one approved session at a time, file-specific random
  tokens, bounded concurrency, and SHA-256 verification when supplied. An
  existing file is never overwritten; duplicate names gain a numbered suffix.
- The receiver stops when you leave its screen, turn it off, lose Wi-Fi/card,
  attach the card over USB, or shut down. The library is checked when leaving.
  Files are staged and published using atomic no-replace rename when
  the card supports it, otherwise using an exclusively created final file.
  Keep extra space for the largest file, and do not pull the card during
  transfers. A sudden power loss can leave a partial file; do not delete
  unrelated files to recover space.
- No internet server, sending, background receiver, firmware flashing or
  changes to the original Car Mode release. Only an experimental SD-card ZIP
  built from this branch is appropriate. Back up `sonix/` and `sonix.sh` first.

The receiver runs as a small, self-contained Go/Linux MIPS little-endian
helper, with a low-memory runtime target and native LVGL controls. The AP80
has only 64 MB RAM: emulator tests are not proof of physical memory headroom,
wireless discovery, throughput, or compatibility with every LocalSend client.
The first physical check should be a tiny synthetic file, followed by a
small album, a duplicate name, a canceled transfer and a library refresh.
