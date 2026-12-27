# 01. Hardware: M5Stack CoreP4X + Faces Bottom3 + Faces Keyboard3

Reference for pin maps, I2C addresses and power topology. Sources: M5Stack
documentation, the CoreP4X schematic (`CoreP4X_SCH_20261112`),
`m5stack/M5CoreP4X-UserDemo` (`m5_corep4_pinmap.h`), `m5stack/M5GFX`,
`m5stack/M5Faces`.

## 1. Components

| Component | SKU | Main ICs | Interface |
|---|---|---|---|
| M5Stack CoreP4X | C157 | Stamp-P4X: ESP32-P4NRW32X **rev v3.2**, 2x RV32 HP cores @ 400 MHz + LP core, 16 MiB flash, 32 MiB PSRAM | host |
| LCD / touch | on-board | 2.64" 480x480 **ST7102** (MIPI-DSI, 2 lanes) + **CST3530** touch | DSI / I2C0 `0x58` |
| Power / IO expander | on-board | **M5PM1** (Stamp TimerPower2 PMIC) + **M5IOE1** (PY32L020, 14 GPIO / PWM / ADC) | I2C0 `0x6E` / `0x4F` |
| Faces Bottom3 | A168 | M5-Bus 30P base with battery and Faces 22P panel bus | M5-Bus |
| Faces Keyboard3 | A003-V3 | 35-key matrix, STM32 MCU, firmware v03, model ID `0x02` | M5-Bus pins 17/18 (I2C0 `0x08`) |

## 2. Differences from M5Stack Tab5 (driver porting source)

| Subsystem | Tab5 | CoreP4X |
|---|---|---|
| SoC | ESP32-P4 rev1.3 | ESP32-P4NRW32X rev v3.2 (needs the rev3 SPL/U-Boot and kernel deltas, see [02](./02-architecture-and-build.md)) |
| Boot | ESP-IDF boot-shim initializes LCD, IO expanders, radio power | no boot-shim: ROM -> U-Boot SPL -> U-Boot -> Linux; Linux drivers do all board power-up |
| USB Serial/JTAG | default PHY (GPIO24/25) | eFuse `USB_PHY_SEL = 1` already burned: debug USB-C = GPIO26/27, USB-C host = GPIO24/25. Do not touch the eFuse. |
| IO expander | 2x PI4IOE5V6408 | M5IOE1 (`0x4F`) + M5PM1 (`0x6E`) |
| Display | 720x1280 MIPI-DSI, boot-shim init | 480x480 ST7102, initialized by the kernel |
| Backlight | LEDC PWM GPIO22 | M5IOE1 `PYG9` PWM |
| Touch | ST7123 `0x55` | CST3530 `0x58`, INT GPIO1, RST M5IOE1 `PYG8` |
| Keyboard | Tab5 keyboard `0x6D` | Faces Keyboard3 `0x08` on I2C0 |
| Audio | ES8388 + ES7210 | ES8311 `0x18` + ES7210 `0x40` + AW8737A |
| RTC | RX8130CE `0x32` | RX8130CE `0x32` (mainline `rtc-rx8010`) |
| IMU | BMI270 | LSM6DS3TR-C `0x6A` (mainline `st_lsm6dsx`) |
| microSD | SPI (`spi-esp32p4-fastbb`) | SDMMC slot 1, 1-bit (`dw_mmc`) |
| Ethernet | none | IP101GRI RMII |
| Wi-Fi | on-board ESP32-C6 SDIO | optional Stamp-AddOn C6, shares SDMMC slot 1 with microSD ([06](./06-peripherals.md) §9) |

## 3. I2C

### 3.1 Internal I2C (`i2c0`): SCL = GPIO9 (LPG9), SDA = GPIO11 (LPG11)

Also routed to M5-Bus pins 17/18, so the Faces Keyboard3 shares this bus.
Keep `clock-frequency = <100000>` (M5PM1 requires Standard Mode).

| Addr | Device | Notes |
|---|---|---|
| `0x08` | Faces Keyboard3 | Direct mode; IRQ optional, 40 Hz polling fallback |
| `0x18` | ES8311 | DAC (playback). Rail: M5IOE1 `PYG1` |
| `0x32` | RX8130CE | RTC, INT -> M5PM1 `PYG4` |
| `0x40` | ES7210 | 4-ch mic ADC (capture). Rail: M5IOE1 `PYG1`; answers only after the audio rail is on |
| `0x4F` | M5IOE1 | `M5IOE1_DEFAULT_ADDR_2`; **not** the standalone default `0x6F` |
| `0x58` | CST3530 | INT GPIO1 (LPG1), RST M5IOE1 `PYG8` |
| `0x6A` | LSM6DS3TR-C | INT -> M5PM1 `PYG0` |
| `0x6E` | M5PM1 | PMIC; IRQ (`PYG2`) -> GPIO0 (LPG0) |

### 3.2 External I2C (`i2c1`, PORT.A): SCL = GPIO16, SDA = GPIO18

PORT.A and M5-Bus pins 20/19. Power: M5IOE1 `PYG5`.

## 4. Expander pin assignments

### 4.1 M5IOE1 (`PYGn` -> Linux GPIO offset `n - 1`)

| Pin | Net | Dir | Function |
|---|---|---|---|
| `PYG1` | `PYB_AU_PWR_EN` | out | audio rail (ES8311 / ES7210) |
| `PYG2` | `PYB_USBA_OUT_EN` | out | USB-A 5 V VBUS |
| `PYG3` | `PYB_SPK_PWR_EN` | out | AW8737A speaker amp |
| `PYG4` | `PYB_P4USBC_OUT_EN` | out | USB-C host 5 V VBUS |
| `PYG5` | `PYB_GROVE_PWR_EN` | out | PORT.A power |
| `PYG6` | `PY_CHG_STAT` | in | charger status |
| `PYG8` | `PYB_TP_RST` | out | CST3530 reset |
| `PYG9` | `PYB_LCD_BL_PWM` | PWM | backlight (PWM channel 0) |
| `PYG10` | `PYB_LCD_PWR_EN` | out | LCD power |
| `PYG11` | `PYB_LCD_RST` | out | ST7102 reset |
| `PYG12` | `PYB_L3B_EN` | out | `3V3_L3B` rail (Ethernet PHY, IR, microSD) |
| `PYG13` | `PYB_SD_DEC` | in | microSD card detect |

### 4.2 M5PM1

| Pin | Net | Function |
|---|---|---|
| `PYG0` | `PYG0_IMU_INT` | IMU interrupt in |
| `PYG1` | `PYG1_CHG_PROG` | charge current select (180 / 650 mA) |
| `PYG2` | `PYG2_IRQ` | aggregated IRQ out -> GPIO0 |
| `PYG4` | `PYG4_RTC_INT` | RTC interrupt in |

## 5. Pin map

### 5.1 M5-Bus

| Pin | Signal | Signal | Pin |
|---|---|---|---|
| 1 | GND | GPIO17 (ADC1) | 2 |
| 3 | GND | GPIO20 (ADC1) | 4 |
| 5 | GND | RST (CHIP_EN) | 6 |
| 7 | LPG7 (MOSI) | GPIO21 (ADC1) | 8 |
| 9 | LPG8 (MISO) | GPIO22 (ADC1) | 10 |
| 11 | LPG10 (SCK) | 3V3 (L3B) | 12 |
| 13 | GPIO38 (RXD0) | GPIO37 (TXD0) | 14 |
| 15 | LPG15 (LP_RX) | LPG14 (LP_TX) | 16 |
| **17** | **LPG11 (I2C0 SDA)** | **LPG9 (I2C0 SCL)** | **18** |
| 19 | GPIO18 (PORT.A SDA) | GPIO16 (PORT.A SCL) | 20 |
| 21 | GPIO39 | LPG12 | 22 |
| 23 | GPIO34 | GPIO23 (ADC1) | 24 |
| 25 | NC / HPWR | GPIO19 (ADC1) | 26 |
| 27 | NC / HPWR | 5V (`5V_INOUT`) | 28 |
| 29 | NC / HPWR | BAT (`VBAT`) | 30 |

The keyboard IRQ wiring differs between host generations, so the keyboard
driver supports both a DT `interrupts` property and polling.

### 5.2 On-board peripherals

- UART0 (fallback console): TXD0 = GPIO37, RXD0 = GPIO38
- USB-C debug/device (USB Serial/JTAG): D- = GPIO26, D+ = GPIO27
- USB-C host (FS): D- = GPIO24, D+ = GPIO25, VBUS = M5IOE1 `PYG4`
- USB-A host (HS, DWC2 + UTMI PHY): VBUS = M5IOE1 `PYG2`
- Ethernet (IP101GRI RMII): REF_CLK G32, TXEN G33, TXD0 G41, TXD1 G35, CRS_DV G28, RXD0 G29, RXD1 G30, MDC G31, MDIO G36, RESET G52; rail M5IOE1 `PYG12`
- microSD (SDMMC slot 1, 1-bit): DAT3 G50, CMD G7, DAT0 G8, CLK G10 (DAT1/DAT2 not wired), CD M5IOE1 `PYG13`; rail M5IOE1 `PYG12`
- I2S0 audio: MCLK G2, BCLK G6, LRCK G4, **G3 (`LPG3_DSIN`) = P4 data out -> ES8311 DSDIN**, **G5 (`LPG5_DOUT`) = ES7210 SDOUT1 -> P4 data in**. ES8311 ASDOUT is not connected (R49 not fitted).
- ES7210 inputs: MIC1 = on-board MEMS mic (U8), MIC2 = MIC2_P/N, MIC3 = speaker AEC loopback, MIC4 unused
- IR: TX G49, RX G13
- Stamp-AddOn C6 (SDIO slot 1): CLK G43, CMD G44, D0..D3 G45..G48, WAKE G40, RESET G42

### 5.3 Power topology

- Inputs: USB-C (`VUSBIN` -> AW32901 -> `PMU_5V_IN`), M5-Bus pin 28 `5V` (`5V_INOUT`, bidirectional through AW35122), M5-Bus pin 30 `BAT` (`VBAT`, charger LGS4056). CoreP4X has no battery of its own; the Faces Bottom3 battery arrives over the M5-Bus.
- M5PM1 (TimerPower2) outputs: `ALWAY3V3(L0)` (always-on LDO), `SYS_VBUS(L0)` (from the SY7088 1.1 A boost when on battery), `3V3_OUT_DCDC`, `3V3_OUT_LDO`.
- ESP32-P4 3.3 V: `VBUS_L2` (MT9700 switch) -> SY8089 buck in the Stamp -> `P4_3V3_L2`.
- Power modes: L0 shipping -> L1 standby (automatic on power-in) -> L2/L3A (P4 running). M5PM1 enters L2/L3A on a single click of the power button, an RTC interrupt, or a charger-state change (so plugging USB powers the P4 automatically; on battery alone, click the power button). Double click, low battery or an I2C command turns L2/L3 off. The L3B rails (LCD, Ethernet, USB-A, microSD, IR, audio) are switched by M5IOE1 from Linux.
- The Faces Bottom3 rear switch keeps the battery connected: with it ON, unplugging USB does not remove power. A true cold boot needs the switch OFF and USB unplugged.
