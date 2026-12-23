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
- The bit-bang SPI node `spi_sd` (`spi-esp32p4-fastbb`, about 0.1 MB/s) is kept, disabled,
  for boards that need slot 1 for the Stamp-AddOn C6.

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

## 9. Optional Wi-Fi (Stamp-AddOn C6, SDIO slot 1)

Slot 1 now drives the microSD card. To use a C6, disable the microSD setup of `&sdmmc`,
enable `spi_sd`, and give `&sdmmc` `pinctrl-0 = <&pins_sdmmc1>`, `bus-width = <4>`,
`mmc-pwrseq = <&c6_pwrseq>`, `non-removable`, `cap-sdio-irq`, `no-mmc` and `no-sd`.

`c6_pwrseq` holds the reset GPIO42. No ESP-Hosted Wi-Fi driver is included in the image.
This setup has not been tested on CoreP4X.
