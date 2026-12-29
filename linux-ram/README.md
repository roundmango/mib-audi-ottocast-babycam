# Your own Linux on the Ottocast dongle

How the dongle in this project was turned from a CarPlay adapter into a small camera receiver.
Tested on **one** dongle: Ottocast L520 set, dongle L520R, Allwinner V851s3 (128 MB DDR3), 16 MB Zbit ZB25VQ128 flash,
AIC8800D80 Wi-Fi. Others may look the same and be different inside.

**You can brick the dongle.** Stop at step 5 if you only want to try it: until then nothing is written to its flash, and a
replug brings the original software back. These are working notes from one build, not a finished product.

Not included, because it is not ours to share: the original firmware, Wi-Fi firmware, and recorded camera messages.

## 1. Loader mode
Open the case. Hold the button on the board while plugging the dongle into the computer. It then appears as USB `1f3a:efe8`
(Allwinner FEL). No soldering. Unplug and replug to leave.

You need `sunxi-fel` from [sunxi-tools](https://github.com/linux-sunxi/sunxi-tools) with this chip's flash pins added:
run `fel/sunxi-tools-v853-spi.py` in its source folder, then `make sunxi-fel`. Set `SUNXI_FEL` to its path.

## 2. Back up first
    sunxi-fel spiflash-read 0 16777216 dongle-backup.bin
    sunxi-fel spiflash-read 0 16777216 dongle-backup-2.bin
    cmp dongle-backup.bin dongle-backup-2.bin

Keep them safe and private: they hold your pairing data. `flash.sh` refuses to work without both.

## 3. Build
On Linux (we used Docker, Ubuntu 24.04):

- `fel/build-loader.sh`: memory setup and launchers. The stock tools assume DDR2; this chip has DDR3, and that was the
  whole reason memory never came up.
- Kernel: [TinyVision](https://github.com/YuzukiHD/TinyVision) (we used `e645bdf9`) in `tv/`, then `src/build.sh`. Its
  scripts expect the files of `src/` and `modules/` together in `/work`.
- Wi-Fi driver: `src/build-wifi.sh`. In `aicwf_sdio.c`, `rwnx_register_hostwake_irq` must start with `ret = 0`, not `-1`,
  or the driver removes itself. Firmware for the AIC8800D80 (U02, SDIO) goes in `fwstage/aic8800d80/`.
- `src/tools.sh` fetches Debian armhf tools into `toolroot/`; hostapd and libsrt 1.5 (in `srtroot/`) come from Debian too.
- `src/camd.c`: receives the camera and serves the video. Links against libsrt.
- `src/stage.sh` collects it all into the boot image. Run `src/build.sh` again afterwards.
- Wi-Fi name and password: copy `modules/hostapd-cam.conf.example` to `hostapd-cam.conf`. **The finished image contains
  that password, so never share the image.**

Put `zImage` (as `zImage-babycam`) and the device tree (as `babycam.dtb`) in this folder, both padded with zeros to a
multiple of 4096 bytes.

## 4. Run it from memory
    ./bootlinux.sh

Writes nothing to flash. The dongle comes up as a USB network adapter at 192.168.77.1 and gives the computer 192.168.77.2.
Video: port 18554 raw H.264, port 18555 framed (what the car reads).

- `dnet.py 'cmd'` runs a command over USB, `dsh.py` does so over the USB serial port, `push.py` copies a file.
- `fel` on the dongle goes back to loader mode without the button.
- The telnet shell has no password. It listens on the USB link only; keep it that way.

## 5. Put it in flash
    python3 make-flash-image.py     # uses the header of your own backup
    ./rehearse.sh                   # boots that image from memory first
    ./flash.sh install --dry-run
    ./flash.sh install              # writes, reads back, compares
    ./flash.sh restore              # puts your original contents back

- **Never write 0x0-0xFFFF.** That is boot0, which also handles the button. Lose it and there may be no way back.
  `flash.sh` leaves everything below 0x50000 alone.
- **The image must end below 8,357,888 bytes.** boot0 keeps its own memory right after that. A bigger image passes the
  rehearsal and still does not start. `make-flash-image.py` checks this.
- Restoring uses the same writing and checking steps as installing, but we have not needed it for real.
- We have not measured how warm the dongle gets on long runs.

## The camera's protocol
Seen between an L520R dongle and L520T camera, on their own 5 GHz network. The camera expects the dongle at 192.168.1.101.

1. The camera broadcasts a 1253-byte hello to UDP 19000 (magic `c001c0de` twice, message type at offset 8).
2. Answer from port 19000 about every 0.3 s with a type 1 message: big-endian width 1280 at 0x09, height 720 at 0x0d,
   port 19998 (16 bit) at 0x15.
3. Send type 25 (0x19) once to start: little-endian view width 1024 at 0x25, height 480 at 0x29. The same message with
   byte 0x4ba = 1 stops it. Repeating the start message restarts the video.
4. The camera then calls UDP 19999 (the port above + 1) over SRT, message mode, no encryption.
5. The payload is a msgpack stream split over SRT messages: `[true, id, name, args, false]`. `MediaFeedFrame` carries
   Annex-B H.264 High, 1280x720, about 20-22 fps; SPS and PPS come once, at the start.

`camd` reads three messages recorded from our own dongle: `msg-idle.bin` (step 2), `msg-start.bin` and `msg-stop.bin`
(step 3). Record them from yours. Do not send unknown message types: one of them could be a firmware update.
