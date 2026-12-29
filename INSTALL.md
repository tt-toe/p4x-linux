# Installation Guide (Windows / macOS / Linux)

[日本語](./INSTALL.ja.md)

This guide explains how to download the prebuilt images for **M5Stack CoreP4X + Faces 3** and install them from **Windows**, **macOS**, or **Linux**.

## 1. Download the Images (v0.2)

Download the prebuilt binaries from the GitHub release:

| Image | Required? | Purpose | Download |
|---|---|---|---|
| `p4-corep4x_full_flash.bin` | **Yes** | Internal 16 MiB SPI flash (SPL, U-Boot, Linux 6.18 XIP kernel, BusyBox rootfs, Wi-Fi/BLE, Dropbear SSH/SCP/SFTP) | [Download v0.2](https://github.com/tt-toe/p4x-linux/releases/download/v0.2/p4-corep4x_full_flash.bin) |
| `p4-corep4x_microsd.img` | Optional (recommended) | microSD card image (X11 / TinyX `Xfbdev`, `dwm`, `st`, `config-x11`, OpenSSH client, ALSA utilities, Japanese input) | [Download v0.2](https://github.com/tt-toe/p4x-linux/releases/download/v0.2/p4-corep4x_microsd.img) |

> **Note:** CoreP4X boots to the framebuffer and serial console with only `p4-corep4x_full_flash.bin`. Adding a microSD card (2 GB or larger) written with `p4-corep4x_microsd.img` automatically starts X11 (`dwm` + `st`) at boot.

## 2. What You Need

- **M5Stack CoreP4X** (optionally with Faces Bottom3 & Faces Keyboard3)
- A **data-capable USB-C cable** connected to the CoreP4X **USB-C port (Data/Pwrin)**
- *(Optional)* A **microSD card** (2 GB or larger) and an SD card reader
- **Python 3** and **`esptool`** (v4.8 or later, with ESP32-P4 support)

---

## 3. Windows

### 3.1 Install `esptool`

Install Python 3 (from [python.org](https://www.python.org/) or Microsoft Store — check *"Add python.exe to PATH"*), then open **PowerShell** or **Command Prompt** and run:

```powershell
pip install esptool
```

### 3.2 Flash `p4-corep4x_full_flash.bin` to CoreP4X

1. Connect CoreP4X via its **USB-C (Data/Pwrin)** port.
2. Open **Device Manager** → **Ports (COM & LPT)** and note the COM port number of **USB Serial Device** (e.g. `COM5`).
3. Run `esptool` in PowerShell / Command Prompt:
   ```powershell
   esptool --chip esp32p4 --port COM5 --baud 460800 write-flash 0x0 p4-corep4x_full_flash.bin
   ```
   - Replace `COM5` with your actual COM port.
   - If the stub upload fails or times out, retry with `--no-stub --baud 115200`:
     ```powershell
     esptool --chip esp32p4 --port COM5 --baud 115200 --no-stub write-flash 0x0 p4-corep4x_full_flash.bin
     ```
   - If automatic download mode entry fails, hold the power/boot button while connecting or resetting, then run the command again.
4. Once flashing completes, press the reset button (or unplug and replug the USB-C cable).

### 3.3 Write `p4-corep4x_microsd.img` to microSD (Optional)

> **Warning:** Writing the image erases all existing partitions and data on the selected microSD card. Double-check the target drive before writing.

Use any raw disk image writer:

- **[Raspberry Pi Imager](https://www.raspberrypi.com/software/)**:
  1. Click **Choose OS** → **Use custom** → select `p4-corep4x_microsd.img`.
  2. Click **Choose Storage** → select your microSD card.
  3. Click **Next** → **No** (skip OS customisation) → **Yes** to write.
- **[balenaEtcher](https://etcher.balena.io/)** or **[Rufus](https://rufus.ie/)**:
  1. Select `p4-corep4x_microsd.img` as the image file (in Rufus, select *DD Image* mode if prompted).
  2. Select your microSD card and start writing.

Safely eject the microSD card and insert it into CoreP4X.

### 3.4 Serial Console on Windows (Optional)

Use **PuTTY**, **Tera Term**, or `python -m serial.tools.miniterm COM5 115200` on the same COM port (`115200` baud, 8N1).

---

## 4. macOS

### 4.1 Install `esptool`

Using Homebrew or `pip3`:

```sh
brew install esptool
# or: pip3 install esptool
```

### 4.2 Flash `p4-corep4x_full_flash.bin` to CoreP4X

1. Connect CoreP4X via its **USB-C (Data/Pwrin)** port.
2. Find the serial device name:
   ```sh
   ls /dev/cu.usbmodem*
   ```
   It will look like `/dev/cu.usbmodem1101`.
3. Flash the image:
   ```sh
   esptool --chip esp32p4 --port /dev/cu.usbmodem1101 --baud 460800 \
     write-flash 0x0 p4-corep4x_full_flash.bin
   ```
   - If needed, fall back to `--no-stub --baud 115200`.
4. Press the reset button or replug the USB-C cable to boot.

### 4.3 Write `p4-corep4x_microsd.img` to microSD (Optional)

You can use **Raspberry Pi Imager** / **balenaEtcher** (same steps as Windows), or write from Terminal:

1. Insert the microSD card and identify its disk number (e.g. `/dev/disk4`):
   ```sh
   diskutil list
   ```
   > **Warning:** Verify the disk number carefully so you do not overwrite your internal macOS drive.
2. Unmount the card and write the image using the raw device (`/dev/rdiskN` is much faster than `/dev/diskN`):
   ```sh
   diskutil unmountDisk /dev/disk4
   sudo dd if=p4-corep4x_microsd.img of=/dev/rdisk4 bs=4m
   sync
   diskutil eject /dev/disk4
   ```
3. Insert the microSD card into CoreP4X.

### 4.4 Serial Console on macOS (Optional)

```sh
screen /dev/cu.usbmodem1101 115200
# Exit screen with: Ctrl-A then K then Y
# Or use: brew install tio && tio /dev/cu.usbmodem1101
```

---

## 5. Linux

### 5.1 Install `esptool`

```sh
pip install esptool
# Or via your distribution package manager if v4.8+ is packaged
```

### 5.2 Flash `p4-corep4x_full_flash.bin` to CoreP4X

1. Connect CoreP4X via its **USB-C (Data/Pwrin)** port. It normally appears as `/dev/ttyACM0`.
2. Ensure you have permission to access the port:
   ```sh
   sudo chmod 666 /dev/ttyACM0
   # For permanent access, add yourself to the dialout or uucp group and re-login:
   # sudo usermod -aG dialout "$USER"   # Debian / Ubuntu
   # sudo usermod -aG uucp "$USER"      # Arch Linux
   ```
3. Flash the image:
   ```sh
   esptool --chip esp32p4 --port /dev/ttyACM0 --baud 460800 \
     write-flash 0x0 p4-corep4x_full_flash.bin
   ```
   - If stub upload fails on your system, pass `--no-stub --baud 115200`.
4. Press the reset button or replug the USB-C cable to boot.

### 5.3 Write `p4-corep4x_microsd.img` to microSD (Optional)

1. Insert the microSD card and check its device name (e.g. `/dev/sdb` or `/dev/mmcblk0`):
   ```sh
   lsblk -o NAME,SIZE,MODEL,TRAN
   ```
   > **Warning:** Specify the whole disk (e.g. `/dev/sdb`), **not** a partition (`/dev/sdb1`), and double-check that it is your microSD card.
2. Unmount any auto-mounted partitions and write the image:
   ```sh
   sudo umount /dev/sdX* 2>/dev/null || true
   sudo dd if=p4-corep4x_microsd.img of=/dev/sdX bs=4M conv=fsync status=progress
   ```
   *(GUI tools such as Raspberry Pi Imager or balenaEtcher also work.)*
3. Remove the microSD card and insert it into CoreP4X.

### 5.4 Serial Console on Linux (Optional)

```sh
tio /dev/ttyACM0
# or: screen /dev/ttyACM0 115200
```

---

## 6. First Boot & Setup

1. Reset or power on CoreP4X. Linux boots in about 10 seconds.
   - Without a microSD card: a login prompt appears on the 480×480 display (`tty1`) and on the USB-C serial console (`ttyGS0`).
   - With the microSD card: X11 (`dwm` + `st` terminal) starts automatically.
2. **Login**: Log in as `user` or `root` (no password by default; set passwords with `passwd`).
3. **System Setup**:
   - In X11: tap **Config** at the top-right corner of the `dwm` bar (or press `Alt+w` / `Alt+c`) to open `config-x11`.
   - From a console / serial shell: run `config-tui`.
   - You can configure Wi-Fi, Bluetooth LE, Display brightness, Audio volume, Hostname/Timezone, Services, Sleep timers, and CPU Governor.
4. **Persistent `/data` partition (optional, on microSD)**:
   To use the remaining space on the microSD card (from 1 GiB to the end of the card) as a persistent `/data` partition, run as `root` on CoreP4X:
   ```sh
   corep4x-data-setup create
   ```
   See [docs/08-openrc-and-packages.md](./docs/08-openrc-and-packages.md) §2 for details.
