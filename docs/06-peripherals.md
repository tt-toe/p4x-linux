# 06. Peripherals

Board drivers, how they are wired, and the constraints to keep. Pins are in
[01](./01-hardware-corep4x-and-faces3.md).

## 1. Driver / patch map

| Patch (`br2-external-corep4x/.../patches/linux/`) | Source in `src/` | Kconfig |
|---|---|---|
| `0001-gpio-pwm-m5ioe1.patch` | `drivers/gpio/gpio-m5ioe1.c` | `GPIO_M5IOE1` |
| `0002-mfd-poweroff-m5pm1.patch` | `drivers/mfd/m5pm1-pmic.c` | `MFD_M5PM1` |
| `0003-input-keyboard-faces3-kbd.patch` | `drivers/input/keyboard/faces3-kbd.c` | `KEYBOARD_FACES3` |
| `0004-video-fbdev-esp32p4-st7102.patch` | `drivers/video/fbdev/esp32p4-dsi-st7102.h` | (base fb driver) |
| `0005-input-touchscreen-cst3530.patch` | `drivers/input/touchscreen/cst3530.c` | `TOUCHSCREEN_CST3530` |
| `0006-spi-esp32p4-fastbb.patch` | `drivers/spi/spi-esp32p4-fastbb.c` | `SPI_ESP32P4_FASTBB` |
| `0007-asoc-es7210.patch` | `sound/soc/codecs/es7210.c` | `SND_SOC_ES7210` |
| `0009-net-esp-hosted.patch` | `drivers/net/esp-hosted/` | `ESP_HOSTED_SDIO` |

SoC-level changes (rev3, SMP, PMP, DMA window, USB PHY, console) are applied
by `src/scripts/wire-kernel-drivers.py`; see [02](./02-architecture-and-build.md).

## 2. microSD (SDMMC slot 1, 1-bit)

- `&sdmmc` (`espressif,esp32p4-dw-mshc`, `slot-id = <1>`) through the GPIO matrix, group
  `corep4x-sd1bit`: CLK G10, CMD G7, DAT0 G8, DAT3 G50 (pull-up only). DAT1/DAT2 are not
  wired, so 4-bit is impossible. `/dev/mmcblk0`, 20 MHz, about 2.3 MB/s read.
- **After flashing this over a build that used SPI, power-cycle the card once** (`reboot`
  from Linux, or power off). A card that was put into SPI mode ignores SD commands until
  it loses power; a reset over USB does not cut its power. The log then shows the bus
  speed falling from 400 to 100 kHz and no `new SDHC card`.
- The Stamp-AddOn C6 shares this slot (§9.3).
- The bit-bang SPI node `spi_sd` (`spi-esp32p4-fastbb`, about 0.1 MB/s) is kept, disabled.

## 3. RTC (RX8130CE `0x32`)

Mainline `CONFIG_RTC_DRV_RX8010` with `compatible = "epson,rx8130", "epson,rx8010"` ->
`/dev/rtc0`. The `corep4x` service runs `hwclock -s -u` at boot and `hwclock -w -u` at shutdown.

## 4. Ethernet (IP101GRI RMII)

`espressif,esp32p4-dwmac` (`CONFIG_STMMAC_ETH`) + `CONFIG_ICPLUS_PHY`,
pin groups `corep4x-emac-rmii` / `corep4x-emac-mdio`, PHY reset GPIO52, rail
`vcc_l3b` -> `eth0`.

## 5. USB host

- USB-A: DWC2 HS host (`espressif,esp32p4-dwc2`), VBUS `vbus_usba` (M5IOE1 `PYG2`).
- rev3 needs the OTG-HS PHY host pull-downs enabled in software
  (`espressif,esp32p4-rev3-usb-phy`, `LP_SYS 0x50110204` bits 1/2). Without them a
  phantom FS device and XactErr appear with nothing attached.
- DWC2 DMA allocates in 64 KiB units from the 320 KiB SRAM default DMA pool.
- `CONFIG_USB_STORAGE`, VFAT, exFAT and ext4 are enabled. High-Speed mass storage
  reads at about 2.4 MB/s.
- USB-A goes through a high-speed hub (`0409:005a`, 3 ports). Full/low-speed devices
  (keyboards, mice) behind it need split transactions, which the DWC2 driver does not
  support in descriptor DMA mode (`SPLIT Transfers are not supported in Descriptor DMA
  mode`, `device descriptor read/64, error -12`). The DT property
  `espressif,buffer-dma` (`patch_dwc2_esp32p4_buffer_dma()`) selects buffer DMA.
- Even in buffer DMA mode, DWC2 starts every complete-split from its interrupt
  handler. When that runs late, the hub's transaction translator drops the
  interrupt-IN data. HID release reports were lost, and the kernel autorepeated the
  key: one Enter press gave a stream of newlines. The log showed releases arriving
  only with the next key press. The DT therefore sets `maximum-speed = "full-speed"`.
  This is the DWC OTG workaround Raspberry Pi uses (`dwc_otg.speed=1`). The root
  port and the hub then run at 12 Mbit/s, FS devices need no split transactions,
  and the hub reports `not running at top speed`. The cost is that USB storage is
  limited to full speed (about 1 MB/s).
- TODO: high speed together with HID devices. A Raspberry Pi FIQ-style experiment
  re-armed the complete-split directly in the channel IRQ, for the next microframe.
  At high speed it still lost about 22 % of the HHKB's interrupt-IN polls: the TT
  never answered within 8 complete-splits. Without the experiment about 24 % were
  lost. Channel IRQs were handled 2 or more microframes late about 10 % of the time,
  at roughly 5000 dwc2 IRQs/s. A real fix needs to cut IRQ latency; options are a
  CLIC pseudo-NMI level or routing the USB IRQ to hart 1. It must also time
  start-splits within the TT budget.
- `CONFIG_USB_HID` + `CONFIG_HID_GENERIC`: USB keyboards appear as `/dev/input/eventN`
  and drive the fbcon console like the Faces Keyboard3. Verified with an HHKB Professional
  (`0853:0100`, full speed).

## 6. Touch

See [04](./04-display-and-touch.md).

## 7. Audio (ES8311 + ES7210 + AW8737A)

Card `CoreP4X ES8311` (`simple-audio-card`), single dai-link, PCM `hw:0,0` for both
playback and capture (full duplex).

| Part | Role |
|---|---|
| I2S0 (`sound/soc/espressif/esp32s31-i2s.c`, `espressif,esp32p4-i2s`) | CPU DAI, AHB-GDMA; outputs MCLK = 256 fs (XTAL 40 MHz fractional divider, coupled to TX clock via `MST_CLK_SEL`) |
| ES8311 `0x18` | codec DAI, **bit and frame clock master**, DAC -> AW8737A speaker amp |
| ES7210 `0x40` | aux device, I2S slave on the ES8311 clocks, SDOUT1 -> G5 |
| AW8737A | `simple-audio-amplifier`, enable = M5IOE1 `PYG3` |

- **Pin group** `corep4x-i2s0` = `{ 2, 6, 4, 5, 3 }`, matching `i2s0_routes` = MCLK, BCK,
  WS, SD-in, SD-out. G5 is the input (ES7210) and G3 the output (ES8311 DSDIN).
  Swapping them drives the ES7210 output net and leaves ES8311 without data.
- **DMA**: GDMA rings and PCM buffers come from the default SRAM DMA pool. AHB-GDMA does
  not return EOF for rings in PSRAM. The AHB-GDMA window must cover
  `0x40000000`..`0x4FFC0000`, or TX never starts (`write error: I/O error`).
- **ES7210 driver** (`es7210.c`): applies the esp-adf slave init sequence at probe and on
  resume. MIC1 (on-board mic) goes to the left channel, MIC2 to the right, 16-bit I2S;
  reading it in a 32-bit slot also works. Mixer: `ADC MIC1 Capture Volume`,
  `ADC MIC2 Capture Volume` (PGA 0..14 = 0..37.5 dB, default 10 = 30 dB).
  No per-stream register work is needed. MIC3 (AEC loopback) is powered but not on SDOUT1.
- **Defaults** (`/etc/init.d/corep4x`): the ES8311 `DAC Playback Volume` resets to 0
  (-95.5 dB, silent). The script sets it to 179 (-6 dB; 191 = 0 dB) and both mic PGAs to 10.
- **Userspace**: `alsa-utils` reduced to `amixer`, `aplay`, `arecord` to fit the 3 MiB rootfs.
  `/tmp` is read-only (SquashFS root); write scratch files to devtmpfs (`/dev`) or to
  mounted storage.

```sh
arecord -D hw:0,0 -f S16_LE -r 16000 -c 2 -d 5 /dev/rec.wav
aplay -D hw:0,0 /dev/rec.wav
```

### 7.1 Power-on chime (U-Boot `board/espressif/esp32p4/boot-chime.c`)

U-Boot proper plays 2000 Hz for 200 ms, then 1000 Hz for 200 ms (square wave,
±6000 of full scale, DAC -6 dB), and boots Linux without waiting for it.

1. Bit-banged I2C on G11/G9 (U-Boot has no I2C driver; the pads' LP IO mux is released):
   M5IOE1 `PYG1` (audio rail) on. The first UID read is retried up to 10 times, as an
   idle PY32 NAKs the first transfers.
2. I2S0 clocks as in Linux: XTAL / (3 + 49/192) = 12.288 MHz MCLK on G2, pads as
   `corep4x-i2s0`. ES8311 init (esp-codec-dev sequence) as master, 48 kHz, BCLK 32 fs,
   I2S 16-bit. I2S0 TX is the slave, 2 x 16-bit slots.
3. M5IOE1 `PYG3` (AW8737A) on. AHB-GDMA channel 1 TX (peripheral 3 = I2S0) runs a
   non-cyclic list of 20 + 20 + 3 descriptors that reuse three 10 ms buffers (2 kHz,
   1 kHz, silence). The last descriptor has EOF.
4. Buffers and descriptors: HP SRAM `0x4FFA0000`..`0x4FFA2000`, written through the
   uncached alias `0x8FFA0000`. This range is outside the Linux memory map and the DMA
   pools, and below the mask-ROM data at `0x4FFA96B8`.
5. U-Boot writes `0xC4E1B007` to LP SRAM `0x5010FFD8`.

Linux must not reset the audio path while the chime plays. `p4_boot_chime_wait()`
(`patch_esp32p4_boot_chime()`) sleeps until AHB-GDMA channel 1 `OUT_TOTAL_EOF`
(`0x50085040` bit 3) is set, at most 1.5 s, then clears the flag. It is called by the
AHB-GDMA probe, the I2S0 probe, the `simple-audio-amplifier` probe (which drives the
enable GPIO low) and the ES8311 component probe (which resets the codec). Only the
first caller can wait. `vcc_audio` has `regulator-boot-on` so the regulator core does
not switch the rail off when it takes the GPIO. The kernel log shows
`p4: waited N ms for the boot chime`.

## 8. IMU (LSM6DS3TR-C `0x6A`)

Mainline `CONFIG_IIO_ST_LSM6DSX_I2C`, `compatible = "st,lsm6ds3tr-c"` -> IIO accel/gyro.

## 9. Wi-Fi and Bluetooth (Stamp-AddOn C6, optional)

The module (ESP32-C6-MINI-1) runs ESP-Hosted-MCU, which does everything up to WPA.
Linux gets `wlan0`, `/dev/esps0` (control messages) and `hci0` (Bluetooth LE). Everything
else works without the module; `wifictl` then says `no-module`.

### 9.1 Use

- X: **touch `Config` at the top right, or press Alt+w / Alt+c** (`config-x11`) and use
  the **Wi-Fi** tab. Choose a network and press Connect. Keys: Up/Down, Enter, `s` scan,
  `o` other (hidden) network, Esc.
- Console / TUI: run `config-tui` (same **Wi-Fi** and **Bluetooth** tabs), or use the
  CLI `wifictl`, `wifictl scan`, `wifictl connect SSID -` (asks for the password),
  `wifictl disconnect`, `wifictl forget SSID`.
- A network is saved when it has worked, and the strongest saved one is joined at boot and
  after a lost link. `/etc/wifi.conf` (flash, root only) has the passwords **in clear text**.
- Open, WPA2 and WPA3 personal networks on 2.4 GHz. No WEP, no 802.1X.
- Bluetooth: `hci0` (BLE over SDIO). ESP-Hosted 2.x (v2.5.2+) boots with the C6 BT
  controller disabled until `FEATURE_CONTROL` (RpcId 387: BT init=1, enable=3) is sent on
  `ESP_SERIAL_IF`. `esp-hosted/main.c` sends those two frames right after
  `send_host_caps_reply()` before `hci_register_dev()`, so `hci0` initializes cleanly at
  boot with no `Opcode 0x0c03 failed: -110` timeout and no C6 firmware reflash. Power
  toggle and BLE scanning are available in the **Bluetooth** tab of `config-x11` and
  `config-tui` via direct Linux HCI sockets (no BlueZ required).

### 9.2 Parts

| Part | Source |
|---|---|
| Kernel driver (`ESP_HOSTED_SDIO`) | `src/drivers/net/esp-hosted/`, from esp-hosted-mcu 3.1.0 `host/linux/eh_host_linux_kmod/driver` (GPL-2.0), plus the 2.x format (§9.4) |
| `wifid`, `wifictl` (one program, flash) | `src/package/wifid/`; service `wifi`; log `/run/wifid.log` |
| `config-x11` (microSD image), `config-tui` (flash) | `src/package/corep4x-config/` (2-pane UI with Wi-Fi and Bluetooth tabs) |

`wifid` codes the few RPC messages by hand (`rpc_v2.proto`), runs `udhcpc` and accepts
commands on the abstract Unix socket `corep4x-wifi`, which also works from the X chroot.
Clients never get a password back. `tests/test-wifid.py` runs it against a simulated C6.

### 9.3 One SDMMC controller for the card and the C6

Both are on slot 1 of the only SDMMC host. The DT has two children of `&sdmmc` with
`espressif,shared-slot`; `patch_sdmmc_shared_slot()` in `wire-kernel-drivers.py` moves the
GPIO matrix to the device whose request is next, so transfers never overlap. Notes:

- After each request the idle controller returns to the C6, because its interrupt is DAT1
  of the SDIO bus. The level is also checked at each switch, so none is lost while the card
  owns the slot.
- All transfers from 4 bytes up use the IDMAC (others: 16). In PIO mode a CMD53 write of
  4 or 12 bytes hung with the data still in the FIFO.

### 9.4 SDIO format of ESP-Hosted-MCU

- C6 side: the module is sold with ESP-Hosted-MCU 2.x (tested: 2.12.1; the M5Stack demo has
  the host side of 2.12.9).
- P4X side: the driver supports the formats of 2.x and 3.x. It reads which one is used from
  the init event of the C6:

| | 2.x | 3.x |
|---|---|---|
| `EH_PRIV_SDIO_BUF_CONFIG` (0x1B) in the init event | no | yes |
| C6 to host | frames without padding; up to 20 pending, so a read can end inside a frame | 4-byte aligned frames, at most 15,872 bytes |
| Host to C6 | one frame per transfer and 1536-byte buffer | several frames per transfer |
| Control messages (RPC), Bluetooth | same | same |

`split_frames()` in `esp_sdio.c` keeps a cut frame for the next read.
`tests/test-esp-hosted-rx.py` runs that function on random streams of both versions.
Flow control uses the buffer credits only; the throttle interrupts of 2.x are turned off.
