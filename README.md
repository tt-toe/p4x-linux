# Linux for M5Stack CoreP4X + Faces 3

[日本語](./README.ja.md)

Native Linux 6.18 (MMU-flavored, SMP) for **M5Stack CoreP4X** (ESP32-P4NRW32X rev v3.x) with **Faces Bottom3 + Faces Keyboard3**. It boots an XIP kernel and a BusyBox root filesystem from flash memory via U-Boot SPL and U-Boot on the ESP32-P4.

## Features

Verified on hardware:

- 480x480 framebuffer console display
- Faces Keyboard3 input (Direct mode with Shift / SYM / FN layers)
- Dual-core SMP
- Battery operation via Faces Bottom3
- USB Serial/JTAG console over the USB-C port
- USB-A host (USB flash drives: VFAT / exFAT / ext4; USB keyboards)
- microSD (SDMMC, 1-bit)
- X11 from microSD with the touch panel as pointer ([docs/07](./docs/07-x11-tinyx-and-microsd.md))
- Audio playback and recording
- Wi-Fi & Bluetooth LE via Stamp-AddOn C6 (factory ESP-Hosted 2.x, [docs/06](./docs/06-peripherals.md) §9)
- SSH / SCP / SFTP in flash (Dropbear + `gesftpserver`)
- Hardware Light Sleep (`echo mem > /sys/power/state`, touch / timer wake) and M5PM1 Deep Sleep standby ([docs/03](./docs/03-power-and-io-expander.md))
- 2-pane configuration UI (`config-x11` & `config-tui`) for Wi-Fi, Bluetooth, Display, Audio, System, Services, and Power

Unverified: RTC, Ethernet and IMU.

## TODO

✅ Verified on hardware, 🟡 Partially supported or included but unverified, ⬜ Not started.

| Category | Item                                              | Status | Notes                                     |
|----------|---------------------------------------------------|--------|-------------------------------------------|
| Boot     | ROM -> SPL -> U-Boot -> XIP kernel & flash memory | ✅     | Prebuilt SPL/U-Boot for rev v3.x included |
| Boot     | Battery operation                                 | ✅     |                                           |
| CPU      | Dual-core (SMP)                                   | ✅     | With LP-SRAM CPU1 hotplug for suspend     |
| Display  | 480x480 framebuffer console                       | ✅     |                                           |
| Display  | Backlight control (`/sys/class/backlight`)        | ✅     | Controlled via `config-x11` / `config-tui` |
| Display  | 2D acceleration (PPA / 2D-DMA)                    | ⬜     |                                           |
| Display  | X11 boot from microSD                             | ✅     | `openrc x11`                              |
| Input    | Faces Keyboard3                                   | ✅     |                                           |
| Input    | Touchscreen                                       | ✅     | Also wakes from Hardware Light Sleep      |
| Input    | USB keyboard / mouse (HID)                        | ✅     | USB-A operates at Full Speed              |
| USB      | USB-A host                                        | ✅     |                                           |
| USB      | USB-C device mode                                 | ⬜     |                                           |
| Storage  | microSD (SPI)                                     | ✅     |                                           |
| Storage  | microSD (SDMMC)                                   | ✅     |                                           |
| Audio    | Playback / recording                              | ✅     |                                           |
| Network  | Ethernet                                          | 🟡     |                                           |
| Network  | Wi-Fi (Stamp-AddOn C6)                            | ✅     | `config-x11` / `config-tui` / `wifictl`; docs/06 §9 |
| Network  | Bluetooth LE (Stamp-AddOn C6)                     | ✅     | `hci0` + BLE scan/power in `config-x11` / `config-tui` (no BlueZ; ESP-Hosted 2.x) |
| Network  | SSH / SCP / SFTP                                  | ✅     | Dropbear + `gesftpserver` in flash, `sftp` on microSD |
| Onboard  | RTC                                               | 🟡     |                                           |
| Onboard  | IMU                                               | 🟡     |                                           |
| Onboard  | IR TX/RX                                          | ⬜     |                                           |
| Power    | Power-off / Deep Sleep via M5PM1                  | ✅     | `poweroff`, M5PM1 L1 standby              |
| Power    | Battery voltage / power source telemetry          | 🟡     | M5PM1 sysfs (`vbat_mv`/`vin_mv`/`pwr_src`); no `power_supply` class yet |
| Power    | Suspend / CPU frequency scaling                   | ✅     | Hardware Light Sleep (`mem`) + `cpufreq` (200/400 MHz) |
| System   | Configuration UI (`config-x11` / `config-tui`)    | ✅     | 2-pane 480x480 GUI & TUI                  |
| System   | Firmware updates from Linux                       | ⬜     |                                           |
| System   | Root filesystem on microSD                        | ✅     | X11 image (`make sd-image`)               |

## Prerequisites

- Linux x86_64 build host (Debian / Ubuntu or WSL2) with ~8 GB of free disk space
- Packages:
  ```sh
  sudo apt-get install -y build-essential git wget cpio unzip rsync bc file python3 libncurses-dev
  pip install esptool   # esptool v4.8 or later with ESP32-P4 support
  ```
- M5Stack CoreP4X (optional: Faces Bottom3 & Faces Keyboard3)
- Data-capable USB-C cable

## Building

```sh
make -C src bootstrap   # Fetch Buildroot, upstream base, and pre-fetch the Linux kernel tarball (first time only)
make image              # Pre-download sources and build the internal 16 MiB flash image
make sd-image           # Pre-download sources and build the optional X11 microSD image
```

This downloads and builds the toolchain, kernel, and rootfs, producing the binary images at:

```
src/out-corep4x/images/p4-corep4x_full_flash.bin
src/out-corep4x-x11-sd/images/p4-corep4x_microsd.img
```

To avoid GitHub `codeload.github.com` `429 Too Many Requests` errors, `bootstrap` / `image` pre-fetch the Linux kernel tarball via shallow `git fetch --depth 1` + `git archive`, `BR2_WGET` retries HTTP 429/5xx responses, and all package sources are downloaded before compilation starts. To share the download cache across multiple checkouts, set `BR2_DL_DIR` (defaults to `src/cache/downloads/buildroot`):

```sh
export BR2_DL_DIR="$HOME/.cache/corep4x-buildroot-dl"
make image
```

Other targets:
- `make source`: Pre-download all Buildroot package sources into `BR2_DL_DIR` without compiling
- `make test`: Run host unit tests for the keyboard driver, Japanese input, Wi-Fi, and config UI
- `make check-sync`: Verify synchronization with the generated Buildroot external tree
- `make -C src help`: List all available targets

Prebuilt SPL and U-Boot binaries for ESP32-P4 rev v3.x are located in `src/board/m5stack-corep4x/firmware/`.
To rebuild them from source using the Buildroot toolchain, run `make image` then `src/board/m5stack-corep4x/firmware/build-firmware.sh`.

## Flashing to CoreP4X

Prebuilt images (v0.2) can be downloaded directly without building from source:

- **Internal 16 MiB Flash (required)**:
  [p4-corep4x_full_flash.bin](https://github.com/tt-toe/p4x-linux/releases/download/v0.2/p4-corep4x_full_flash.bin)
- **microSD X11 image (optional, for X11 / dwm / st / OpenSSH / ALSA)**:
  [p4-corep4x_microsd.img](https://github.com/tt-toe/p4x-linux/releases/download/v0.2/p4-corep4x_microsd.img)

For step-by-step installation instructions on **Windows, macOS, and Linux**, see **[INSTALL.md](./INSTALL.md)**.

Quick start on Linux:

1. Connect the CoreP4X **USB-C port (Data/Pwrin)** to your PC. It will appear as a USB Serial/JTAG device (typically `/dev/ttyACM0`). Grant access by running `sudo chmod 666 /dev/ttyACM0` or adding yourself to the `uucp` / `dialout` group.
2. Flash the internal flash image:
   ```sh
   esptool --chip esp32p4 --port /dev/ttyACM0 --baud 460800 \
     write-flash 0x0 p4-corep4x_full_flash.bin
   ```
   - `esptool` automatically enters download mode over USB Serial/JTAG. If this fails, hold down the boot/power button to enter download mode manually and retry (or pass `--no-stub --baud 115200`).
3. *(Optional)* Write `p4-corep4x_microsd.img` to a microSD card (2 GB or larger) and insert it into CoreP4X:
   ```sh
   sudo dd if=p4-corep4x_microsd.img of=/dev/sdX bs=4M conv=fsync status=progress
   ```
4. After flashing, reset the device (press the reset button or replug the USB cable). Linux will boot in about 10 seconds.

## Usage

- **Display**: A login prompt appears on `tty1`: `user` or `root` (no passwords; set them with `passwd`). Type using Faces Keyboard3 (or a USB keyboard connected to the USB-A port).
  - `aA`: Shift (single tap for one-shot shift; double tap to lock)
  - `SYM`: Numbers and symbols
  - `FN`: Arrow keys, Tab, Esc, Home/End/PgUp/PgDn, and brackets
  - `ALT`: Acts as Ctrl
- **Serial console**: Open `/dev/ttyACM0` on the host (e.g., `tio /dev/ttyACM0`) and log in as `root` or `user` (no password).
- **Battery operation**: Turn ON the switch on the back of Faces Bottom3 and press the CoreP4X power button once to boot without external power. Turn the rear switch OFF to power off completely.
- **Audio**:
  ```sh
  arecord -D hw:0,0 -f S16_LE -r 16000 -c 2 -d 5 /dev/rec.wav
  aplay   -D hw:0,0 /dev/rec.wav
  amixer -c0 cset name='DAC Playback Volume' 191        # 0 dB
  amixer -c0 cset name='ADC MIC1 Capture Volume' 6      # Mic gain 18 dB
  ```
  The root filesystem is a read-only SquashFS. Changes to `/etc` are kept on the flash, and `/root`, `/home` and `/data` are on the microSD card. `/tmp` is RAM (4 MB). See [docs/08](./docs/08-openrc-and-packages.md) §2.
- **Setup / Configuration**: Run `config-tui` from the console/serial prompt, or tap `Config` at the top right in X11 (or press `Alt+w` / `Alt+c`) to open `config-x11`.
- **Backlight brightness**: `/sys/class/backlight/backlight/brightness` (or Display tab in `config-x11` / `config-tui`)

## Documentation

- Installation guide (Windows / macOS / Linux): [`INSTALL.md`](./INSTALL.md)
- Design documents for developers and AI agents: [`docs/`](./docs/)
- Repository guidelines and conventions: [`AGENTS.md`](./AGENTS.md)

## License

GPL-2.0 ([`LICENSE`](./LICENSE)) - Copyright (C) 2026 TTT.

## Acknowledgments

This project builds upon and references the following projects. Many thanks to their authors:

- **[GrieferPig/esp32-s31-linux](https://github.com/GrieferPig/esp32-s31-linux)**:
  Used for MMU-flavored Linux on ESP32-P4, Buildroot integration, U-Boot SPL / U-Boot, and the kernel foundation.
- **[tsuyoshi-otake/m5stack-tab5-linux](https://github.com/tsuyoshi-otake/m5stack-tab5-linux)**:
  Source for porting ESP32-P4 board drivers for M5Stack Tab5, including the keyboard, framebuffer, microSD, and audio drivers. The CLIC adjustments required for SMP are based on [m5stamp-p4-c6-linux](https://github.com/tsuyoshi-otake/m5stamp-p4-c6-linux).
- Hardware documentation and reference implementations from M5Stack (M5GFX, M5IOE1, M5Faces, M5CoreP4X-UserDemo) and Espressif ESP-IDF.
