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
- microSD (over SPI)
- Audio playback and recording

Unverified: touchscreen, RTC, Ethernet, IMU, and X11 (via microSD) ([docs/07](./docs/07-x11-tinyx-and-microsd.md)).

## TODO

✅ Verified on hardware, 🟡 Partially supported or included but unverified, ⬜ Not started.

| Category | Item                                              | Status | Notes                                     |
|----------|---------------------------------------------------|--------|-------------------------------------------|
| Boot     | ROM -> SPL -> U-Boot -> XIP kernel & flash memory | ✅     | Prebuilt SPL/U-Boot for rev v3.x included |
| Boot     | Battery operation                                 | ✅     |                                           |
| CPU      | Dual-core (SMP)                                   | ✅     |                                           |
| Display  | 480x480 framebuffer console                       | ✅     |                                           |
| Display  | Backlight control (`/sys/class/backlight`)        | 🟡     |                                           |
| Display  | 2D acceleration (PPA / 2D-DMA)                    | ⬜     |                                           |
| Display  | X11 boot from microSD                             | 🟡     | Unverified                                |
| Input    | Faces Keyboard3                                   | ✅     |                                           |
| Input    | Touchscreen                                       | 🟡     |                                           |
| Input    | USB keyboard / mouse (HID)                        | ✅     | USB-A operates at Full Speed              |
| USB      | USB-A host                                        | ✅     |                                           |
| USB      | USB-C device mode                                 | ⬜     |                                           |
| Storage  | microSD (SPI)                                     | ✅     |                                           |
| Storage  | microSD (SDMMC)                                   | ⬜     |                                           |
| Audio    | Playback / recording                              | ✅     |                                           |
| Network  | Ethernet                                          | 🟡     |                                           |
| Network  | Wi-Fi / Bluetooth                                 | ⬜     |                                           |
| Onboard  | RTC                                               | 🟡     |                                           |
| Onboard  | IMU                                               | 🟡     |                                           |
| Onboard  | IR TX/RX                                          | ⬜     |                                           |
| Power    | Power-off via M5PM1                               | 🟡     |                                           |
| Power    | Battery level / charging status (`power_supply`)  | ⬜     |                                           |
| Power    | Suspend / CPU frequency scaling                   | ⬜     |                                           |
| System   | Firmware updates from Linux                       | ⬜     |                                           |
| System   | Root filesystem on microSD                        | 🟡     | Planned for the X11 image                 |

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
make -C src bootstrap   # Fetch the pinned version of Buildroot into src/buildroot (first time only)
make image              # Build the full image
```

This downloads and builds the toolchain, kernel, and rootfs, producing the final binary image at:

```
src/out-corep4x/images/p4-corep4x_full_flash.bin
```

Other targets:
- `make test`: Run host unit tests for the keyboard driver
- `make check-sync`: Verify synchronization with the generated Buildroot external tree
- `make -C src help`: List all available targets

Prebuilt SPL and U-Boot binaries for ESP32-P4 rev v3.x are located in `src/board/m5stack-corep4x/firmware/`.
To rebuild them from source using the Buildroot toolchain, run `make image` then `src/board/m5stack-corep4x/firmware/build-firmware.sh`.

## Flashing to CoreP4X

1. Connect the CoreP4X **USB-C port(Data/Pwrin)** to your PC. It will appear as a USB Serial/JTAG device (typically `/dev/ttyACM0` on Linux). Grant access by running `sudo chmod 666 /dev/ttyACM0` or adding yourself to the `uucp` / `dialout` group.
2. Flash the image:
   ```sh
   esptool --chip esp32p4 --port /dev/ttyACM0 --baud 460800 \
     write-flash 0x0 src/out-corep4x/images/p4-corep4x_full_flash.bin
   ```
   - esptool automatically enters download mode over USB Serial/JTAG. If this fails, hold down the power button to enter download mode manually and retry.
3. After flashing, reset the device (press the reset button or replug the USB cable). Linux will boot in about 10 seconds.

## Usage

- **Display**: A root shell appears on `tty1`. Type using Faces Keyboard3 (or a USB keyboard connected to the USB-A port).
  - `aA`: Shift (single tap for one-shot shift; double tap to lock)
  - `SYM`: Numbers and symbols
  - `FN`: Arrow keys, Tab, Esc, Home/End/PgUp/PgDn, and brackets
  - `ALT`: Acts as Ctrl
- **Serial console**: Open `/dev/ttyACM0` on the host (e.g., `tio /dev/ttyACM0`) and log in as `root` (no password).
- **Battery operation**: Turn ON the switch on the back of Faces Bottom3 and press the CoreP4X power button once to boot without external power. Turn the rear switch OFF to power off completely.
- **Audio**:
  ```sh
  arecord -D hw:0,0 -f S16_LE -r 16000 -c 2 -d 5 /dev/rec.wav
  aplay   -D hw:0,0 /dev/rec.wav
  amixer -c0 cset name='DAC Playback Volume' 191        # 0 dB
  amixer -c0 cset name='ADC MIC1 Capture Volume' 6      # Mic gain 18 dB
  ```
  The root filesystem is a read-only SquashFS and `/tmp` is not writable. Temporary, store files in `/dev` (RAM), on a USB flash drive, or on a microSD card.
- **Backlight brightness**: `/sys/class/backlight/backlight/brightness`

## Documentation

Design documents for developers and AI agents are located in [`docs/`](./docs/).
See [`AGENTS.md`](./AGENTS.md) for repository guidelines and conventions.

## License

GPL-2.0 ([`LICENSE`](./LICENSE)) - Copyright (C) 2026 TTT.

## Acknowledgments

This project builds upon and references the following projects. Many thanks to their authors:

- **[GrieferPig/esp32-s31-linux](https://github.com/GrieferPig/esp32-s31-linux)**:
  Used for MMU-flavored Linux on ESP32-P4, Buildroot integration, U-Boot SPL / U-Boot, and the kernel foundation [207].
- **[tsuyoshi-otake/m5stack-tab5-linux](https://github.com/tsuyoshi-otake/m5stack-tab5-linux)**:
  Source for porting ESP32-P4 board drivers for M5Stack Tab5, including the keyboard, framebuffer, microSD, and audio drivers [208]. The CLIC adjustments required for SMP are based on [m5stamp-p4-c6-linux](https://github.com/tsuyoshi-otake/m5stamp-p4-c6-linux) [37].
- Hardware documentation and reference implementations from M5Stack (M5GFX, M5IOE1, M5Faces, M5CoreP4X-UserDemo) and Espressif ESP-IDF.






































# Linux for M5Stack CoreP4X + Faces 3

[日本語](./README_ja.md)

Native Linux 6.18 (MMU-flavored, SMP) for the **M5Stack CoreP4X** (ESP32-P4NRW32X rev v3.x)
with **Faces Bottom3 + Faces Keyboard3**. It boots directly from the ESP32-P4 ROM through
U-Boot SPL and U-Boot into an XIP kernel with a BusyBox root filesystem, all in the 16 MiB flash.

## Features

Verified on hardware:

- 480x480 ST7102 MIPI-DSI LCD with framebuffer console (root shell on the LCD)
- Faces Keyboard3 input (Direct mode, Shift/SYM/FN layers, hot-plug)
- Both HP cores (SMP)
- Standalone boot from the Faces Bottom3 battery without a USB host
- USB Serial/JTAG console on the USB-C port
- USB-A host (USB mass storage: VFAT / exFAT / ext4, USB keyboards)
- Power-on chime and "CoreP4X Linux v0" LCD logo from U-Boot
- microSD (SPI)
- Audio playback (ES8311 + AW8737A) and recording (ES7210, on-board microphone)

Drivers included but not verified in the current tree: CST3530 touch, RX8130CE RTC,
IP101GRI Ethernet, LSM6DS3TR-C IMU. An optional X11 microSD image is also included and
untested (see [docs/07](./docs/07-x11-tinyx-and-microsd.md)).

## Status / TODO

What a Linux for the CoreP4X is expected to do, and where this tree stands.
✅ verified on hardware, 🟡 partial or included but unverified, ⬜ not started.

| Area | Item | Status | Notes |
|---|---|---|---|
| Boot | ROM -> SPL -> U-Boot -> XIP kernel, 16 MiB flash | ✅ | rev v3.x SPL/U-Boot bundled |
| Boot | Standalone (battery, no USB host) | ✅ | |
| Boot | Power-on chime and LCD logo from U-Boot | ✅ | |
| CPU | Both HP cores (SMP) | ✅ | |
| Display | 480x480 ST7102 framebuffer console | ✅ | |
| Display | Backlight control (`/sys/class/backlight`) | 🟡 | |
| Display | 2D acceleration (PPA / 2D-DMA) | ⬜ | |
| Display | X11 (TinyX) on microSD | 🟡 | untested |
| Input | Faces Keyboard3 | ✅ | |
| Input | CST3530 touch | 🟡 | |
| Input | USB keyboard / mouse (HID) | ✅ | USB-A runs at full speed |
| USB | USB-A host, mass storage | ✅ | |
| USB | High speed with FS/LS devices behind the hub | ⬜ | needs low-latency split handling (see docs/06 §5) |
| USB | USB-C device mode (gadget) | ⬜ | |
| Storage | microSD (SPI) | ✅ | |
| Storage | microSD (SDMMC 4-bit) | ⬜ | |
| Audio | ES8311 playback / ES7210 recording | ✅ | |
| Network | IP101GRI Ethernet | 🟡 | |
| Network | Wi-Fi / Bluetooth (ESP32-C6, ESP-Hosted) | ⬜ | |
| Sensors | RX8130CE RTC | 🟡 | |
| Sensors | LSM6DS3TR-C IMU | 🟡 | |
| Power | M5PM1 power-off | 🟡 | |
| Power | Battery level / charge status (`power_supply`) | ⬜ | |
| Power | Suspend / CPU frequency scaling | ⬜ | |
| Peripherals | IR transmitter / receiver | ⬜ | |
| System | Firmware update from Linux (flash writing) | ⬜ | |
| System | Larger root filesystem on microSD | 🟡 | X11 image only |

## Requirements

- Linux x86_64 build host (Debian/Ubuntu or WSL2), about 8 GB free disk space
- Packages:
  ```sh
  sudo apt-get install -y build-essential git wget cpio unzip rsync bc file python3 libncurses-dev
  pip install esptool   # esptool v4.8 or newer with ESP32-P4 support
  ```
- M5Stack CoreP4X, plus Faces Bottom3 and Faces Keyboard3 for keyboard input and battery operation
- A USB-C data cable

## Build

```sh
make -C src bootstrap   # fetch the pinned Buildroot into src/buildroot (first time only)
make image              # build everything
```

The first build downloads and compiles the toolchain, kernel and rootfs, which takes a while.
The result is a full 16 MiB flash image:

```
src/out-corep4x/images/p4-corep4x_full_flash.bin
```

Other targets: `make test` runs the keyboard driver host tests, `make check-sync` verifies the
generated Buildroot layer, and `make -C src help` lists all targets.

The prebuilt SPL/U-Boot for ESP32-P4 rev v3.x is in `src/board/m5stack-corep4x/firmware/`.
To rebuild it from source, run `src/board/m5stack-corep4x/firmware/build-firmware.sh`
after the first `make image`, because it uses the Buildroot toolchain.

## Install on the CoreP4X

1. Connect the CoreP4X **USB-C port** to the PC. It enumerates as a USB Serial/JTAG device,
   usually `/dev/ttyACM0`. Make it accessible, for example with
   `sudo chmod 666 /dev/ttyACM0`, or add yourself to the `uucp`/`dialout` group.
2. Write the image:
   ```sh
   esptool --chip esp32p4 --port /dev/ttyACM0 --baud 460800 \
     write-flash 0x0 src/out-corep4x/images/p4-corep4x_full_flash.bin
   ```
   Older esptool versions use `esptool.py ... write_flash`. esptool enters download mode
   automatically over USB Serial/JTAG. If that fails, long-press the power button to enter
   download mode and retry.
3. Reset the board: press the reset/power button or unplug and replug USB.
   Linux comes up in about 10 seconds.

## Using it

- **LCD**: a root shell on `tty1`. Type with Faces Keyboard3: `aA` = Shift (tap once for one
  character, double-tap to lock), `SYM` = numbers/symbols, `FN` = arrows, Tab, Esc,
  Home/End/PgUp/PgDn, brackets. `ALT` acts as Ctrl.
- **Serial console**: open `/dev/ttyACM0` (for example `tio /dev/ttyACM0`) and log in as `root` (no password).
- **Battery operation**: with the Faces Bottom3 rear switch ON, single-click the CoreP4X power
  button. The board boots without USB. Switch OFF and unplug USB to power it off completely.
- **Audio**:
  ```sh
  arecord -D hw:0,0 -f S16_LE -r 16000 -c 2 -d 5 /dev/rec.wav
  aplay   -D hw:0,0 /dev/rec.wav
  amixer -c0 cset name='DAC Playback Volume' 191        # 0 dB
  amixer -c0 cset name='ADC MIC1 Capture Volume' 6      # 18 dB mic gain
  ```
  The root filesystem is read-only SquashFS and `/tmp` is not writable. Use `/dev` (RAM),
  a USB stick or a microSD for files.
- **Backlight control**: `/sys/class/backlight/backlight/brightness`

## Documentation

Design and porting notes for developers and coding agents are in [`docs/`](./docs/).
Repository rules are in [`AGENTS.md`](./AGENTS.md).

## License

GPL-2.0. See [`LICENSE`](./LICENSE). Copyright (C) 2026 TTT.

## Acknowledgements

This project is built on and inspired by the following work. Many thanks to their authors.

- **[GrieferPig/esp32-s31-linux](https://github.com/GrieferPig/esp32-s31-linux)**: the
  ESP32-P4 MMU-flavored Linux port, Buildroot integration, U-Boot SPL/U-Boot and kernel that this project is based on.
- **[tsuyoshi-otake/m5stack-tab5-linux](https://github.com/tsuyoshi-otake/m5stack-tab5-linux)**:
  ESP32-P4 board drivers and hardware findings for the M5Stack Tab5. The keyboard, framebuffer, SPI microSD and I2S/ES7210 audio support here were adapted from it. The IRQ-entry CLIC level fix needed for SMP comes from the same author's
  [m5stamp-p4-c6-linux](https://github.com/tsuyoshi-otake/m5stamp-p4-c6-linux).
- M5Stack's open-source M5GFX, M5IOE1, M5Faces and M5CoreP4X-UserDemo, and Espressif's ESP-IDF, as hardware references.
