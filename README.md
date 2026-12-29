# mib-audi-ottocast-babycam

Shows an Ottocast baby camera in a small window over wireless CarPlay on an Audi MMI (MIB2 High, MHI2Q, MU1316), on the
centre screen or in the Virtual Cockpit.

![Preview, drawn with the real shader over a made-up map](overlay/preview/preview.png)

    camera -> dongle running its own Linux (5 GHz access point) -> car USB -> window over CarPlay

A hobby project for one car and one camera. It is published to read and learn from, not as something ready to install.

**Status:** window, move and resize work in the car. A first version of the Virtual Cockpit picture did too. The buttons below are
tested on a computer only, not in the car yet.

## Warnings
- It changes files on the car's MMI and needs custom software on the dongle. Both can stop working. Your risk; no warranty.
- The driver should not watch video. In many places a video picture in the driver's view is illegal. It is meant for a passenger.
- It is not a safety device or a baby monitor. Do not rely on it.
- Not affiliated with Audi, Apple, Ottocast or the author of the CarPlay mod.

## What is here
- `overlay/`: program in the car (QNX) that decodes and draws the picture. The look is in `tile_shader.h`.
- `hmi/`: button, touchpad and knob handling, added to the CarPlay mod's `carplay_hook.jar`.
- `car/`: SD card installer and uninstaller, with tests.
- `linux-ram/`: the dongle: getting in, backing up, our own Linux, flashing, and the camera's protocol. **[Setup guide](linux-ram/README.md)**.
  No firmware or recorded camera messages included.
- `MacApp/`: small viewer for testing the dongle on a Mac.

Controls, on the unlabelled button right of the knob while CarPlay is on screen:

| Button | Does |
|---|---|
| One press | Show or hide on the centre screen |
| Two quick presses | Show in the Virtual Cockpit for 10 seconds, over the CarPlay map; two more end it early |
| Hold | Move (touchpad) and resize (knob) on the centre screen |

## How it hooks into the CarPlay mod
Against pre-release 2026-12-26 (17:50). Seen on one car only (MHI2Q_US_AUG22_P5145).

- **Start:** one added line in `carplay_monitor.sh` starts `babycam_start.sh`, before the renderers. The camera waits 25 s so the cluster map is up first.
- **Picture:** its own process and a full-screen transparent window, displayable 96, listed in main context 78 by a patched `DisplayManagerMIB2High`. The decoder is the mod's `sink_omx_qnx.c`, nearly unchanged.
- **Virtual Cockpit:** a second window, displayable 95, on terminal 1. Contexts 83-85 are copies of the mod's 80-82 with 95 added.
  The only hook is the 250 ms `getCurrentContextID` check in `AltScreenModule.switchLoop`, so switching stays on the mod's own
  thread, and the mod always sees its own context number. Which cockpit tab is open cannot be read on this car.
- **Input:** `CursorPad` and `CarplayDSILifecycleController$TerminalModeDSIKeyEventsController` are patched to pass events through `BabyCam.java`. The right softkey (HMI code 11) is used because it did nothing in CarPlay. RADIO and the favourites are untouched.
- **Link:** the dongle appears as a USB ECM network adapter. Only the interface with the dongle's own MAC address is configured.

What we ran into:

- Closing and reopening the camera's decoder on each hide and show ended in a frozen picture, then frozen audio, while the cluster map was in use. Keeping it open and drawing a transparent picture instead fixed it. The cause is suspected, not proven: we have no logs of the failure.
- In all three logs taken right after an installer reboot, `dio_manager` exited once and came back, with ECONNRESET logged in two of them. It did not happen in the one log of a normal start.

## Build
Needs macOS, Docker with a QNX 6.5 toolchain image (`qnx65-armv7-toolchain:15`), and
[luka-dev/mib2q-carplay-rgi](https://github.com/luka-dev/mib2q-carplay-rgi) in `vendor/mib2q-carplay-rgi`
at commit `ac6817a38d68e34a8e8d38f08e84f2a08644af89`. Point `BABYCAM_RELEASE` at that mod's installer zip of
2026-12-26 (17:50). Then run `overlay/build.sh`, `hmi/build.sh`, `car/build.sh`.

Choose your own long Wi-Fi password in `linux-ram/modules/hostapd-cam.conf`; do not keep a camera on its factory password.

## Credits and licence
Built on [mib2q-carplay-rgi](https://github.com/luka-dev/mib2q-carplay-rgi), Copyright (c) 2026 LuKa (@LuKa_dev), GPL-3.0-or-later.
`overlay/decoder/` is copied from it (`sink_omx_qnx.c` has small changes, listed in its README), and `overlay/cam_present.c` is based on it.

This project is licensed under the GNU General Public License v3.0 or later, see [LICENSE](LICENSE), except the Linux kernel
parts in `linux-ram/` (kernel settings, device tree and `wlanstub`), which are GPL-2.0 like the kernel, and `linux-ram/fel/syterkit.patch`,
which is GPL-2.0-or-later like [SyterKit](https://github.com/YuzukiHD/SyterKit).
No Audi, Apple, Ottocast or camera software is included.
