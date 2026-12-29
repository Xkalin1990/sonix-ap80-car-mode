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

## Experimental LocalSend receiver

An optional separate build adds receive-only LocalSend support alongside Car
Mode on the AP80 Pro Max. The existing Car Mode release remains available.

- [LocalSend + Car Mode release and checksum](https://github.com/Xkalin1990/sonix-ap80-car-mode/releases/tag/ap80-car-v2.1.2-car.localsend.1)
- [Download the SD-card ZIP](https://github.com/Xkalin1990/sonix-ap80-car-mode/releases/download/ap80-car-v2.1.2-car.localsend.1/sonix-ap80-car-mode-sdcard.zip)
- [Receiver source and full instructions](https://github.com/Xkalin1990/sonix-ap80-car-mode/tree/localsend-receiver)

Connect the player and phone/computer to the same trusted Wi-Fi network.
Swipe down and tap the LocalSend tile to start receiving, tap again to stop,
or hold to open receiver settings. You can also open **Wireless > LocalSend**.
Choose an existing SD-card download folder (default **Music/Incoming**),
optionally enable PIN verification, and accept or decline each incoming
transfer on the player. The receiver stops when you leave its screen.

Follow the SD-card installation instructions above; no firmware flash is
needed for a device with the working Sonix boot menu. Simulator, MIPS build,
protocol and emulated HTTPS transfer tests passed, but physical-device Wi-Fi,
memory and phone compatibility remain unverified. Back up before installing
and start with a small test file.

## Development and credits

- [Car Mode technical notes and verification](docs/car-mode.md)
- [Upstream AP80 README (preserved)](README.upstream.md)
- [Upstream AP80 build instructions](ap80/BUILD.md)
- [Original Sonix feature list](FEATURES.md)

Car Mode source is distributed under the same GPL-3.0-or-later licence as the
upstream project. All credit for the original Sonix player goes to
[Tartarus6/sonix-player](https://github.com/Tartarus6/sonix-player) and the
original AP80 port to [Fos4ity](https://github.com/Fos4ity/sonix-ap80).
