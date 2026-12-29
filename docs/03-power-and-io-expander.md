# 03. Power Management (M5PM1) and IO Expander (M5IOE1)

CoreP4X has no boot-shim. Every peripheral rail, reset and the backlight is
driven from Linux through two M5Stack I2C controllers: M5IOE1 and M5PM1.

## 1. M5IOE1 (`src/drivers/gpio/gpio-m5ioe1.c`, `CONFIG_GPIO_M5IOE1`)

- I2C0 address **`0x4F`**.
- A single I2C driver provides a `gpio_chip` (14 lines, `PYGn` = offset `n - 1`) and a
  `pwm_chip` (`devm_pwmchip_alloc`, 4 channels).
- Probe must not overwrite the output latches (non-destructive probe). It writes
  `I2C_CFG (0x23) = 0x00` to disable PY32 I2C idle sleep, as M5GFX does.

### 1.1 Registers (`m5stack/M5IOE1`)

| Reg | Name | Function |
|---|---|---|
| `0x00..0x02` | `UID_L/H`, `REV` | ID, firmware revision |
| `0x03..0x04` | `GPIO_MODE_L/H` | direction (1 = out); `_L` = P1..P8, `_H` = P9..P14 |
| `0x05..0x06` | `GPIO_OUT_L/H` | output level |
| `0x07..0x08` | `GPIO_IN_L/H` | input level |
| `0x09..0x0C` | `GPIO_PU_L/H`, `GPIO_PD_L/H` | pull-up / pull-down |
| `0x13..0x14` | `GPIO_DRV_L/H` | drive mode (default open-drain; set for push-pull) |
| `0x1B..0x22` | `PWM1..4_DUTY_L/H` | 12-bit duty; `_H` bit7 = EN, bit6 = POL, bits3:0 = duty[11:8] |
| `0x25..0x26` | `PWM_FREQ_L/H` | PWM frequency in Hz (default 500) |
| `0x90` | `PULSE` | AW8737A amplifier mode pulse |

All outputs default to open-drain. Configure push-pull for lines without an
external pull-up.

### 1.2 PWM backlight

- `PYG9` = PWM channel 0 (`PWM1`, `0x1B/0x1C`). Channel-to-pin map: ch0 -> IO9, ch1 -> IO8,
  ch2 -> IO11, ch3 -> IO10.
- When enabling a channel, `apply()` must also set the pin to output + push-pull;
  otherwise M5IOE1 produces no PWM output.
- DT: `backlight { compatible = "pwm-backlight"; pwms = <&m5ioe1 0 1000000 0>; }` ->
  `/sys/class/backlight/backlight/brightness`. the `corep4x` service sets 50 % at boot.

## 2. M5PM1 (`src/drivers/mfd/m5pm1-pmic.c`, `CONFIG_MFD_M5PM1`)

- I2C0 address **`0x6E`**, 100 kHz.
- Power-off / restart through `devm_register_sys_off_handler`: write `SYS_CMD (0x0C)` =
  `0xA1` (shutdown) or `0xA2` (reset).
- Telemetry: `PWR_SRC (0x04)` (0 = 5VIN, 1 = 5VINOUT, 2 = BAT), `VBAT (0x22/0x23)`,
  `VIN (0x24/0x25)`, `5VINOUT (0x26/0x27)` (mV, 16-bit LE).
- Probe reads `0x00..0x03` to check the link. **Never write `PWR_CFG (0x06)` `LDO_EN`**:
  that can cut the system's own supply.

## 3. Power-up ordering

1. `i2c0` probes.
2. M5PM1 and M5IOE1 probe and register the GPIO/PWM chips. The fixed regulators
   `vcc_lcd`, `vcc_l3b`, `vcc_audio`, `vbus_usba` and `vbus_usbc` then become available.
3. The consumers get their regulator, reset GPIO or PWM and defer (`-EPROBE_DEFER`)
   until M5IOE1 is ready. Consumers: LCD, touch, microSD/Ethernet (L3B), audio
   (ES8311/ES7210), USB host.

`vcc_audio` is `regulator-always-on`, because ASoC fails with `-ENXIO` if
ES8311 probes while the rail is off. ES7210 takes `AVDD-supply = <&vcc_audio>`
so that fw_devlink orders it after the rail.

## 4. Hardware Light Sleep (`src/drivers/soc/esp32p4-pm.c`, `CONFIG_ESP32P4_PM`)

CoreP4X implements Linux `platform_suspend_ops` (`echo mem > /sys/power/state`)
using ESP32-P4 rev v3.x Clock-Gating Light Sleep:

- **CPU1 hotplug**: offline CPU1 parks in `wfi` inside always-on LP SRAM
  (`0x50108080`) with only its hardware IPI doorbell enabled, avoiding hardware
  reset (which faults CPU0 accesses to the peer CLIC window) and Mask-ROM
  re-entry.
- **Peripherals**:
  - `esp32p4-fb` / `esp32p4-dsi`: turns off backlight, sends ST7102 `0x28`
    (DISPOFF) + `0x10` (SLPIN), and stops DPI/VDMA; on resume restarts DPI/VDMA
    without clearing the framebuffer (preserving X11/fbcon), sends `0x11`
    (SLPOUT) + `0x29` (DISPON), and restores backlight.
  - `cst3530`: acknowledges pending reports on suspend/resume so the active-low
    touch INT line (`GPIO1` / `LPG1`) returns HIGH before sleep and the wake tap
    does not click.
  - `esp-hosted` (`mmc@2`): sets `MMC_PM_KEEP_POWER` (`keep-power-in-suspend;`)
    and drains in-flight SDIO transfers; shared-slot `dw_mmc` disables async
    suspend so `mmc0` and `mmc1` never interleave.
  - `dwc2`: quiesces IRQ 29 across PHY powerdown and clears stale `MODEMIS` on
    resume.
- **LP SRAM sleep stub (`0x50109000`, verified by `check-flash-ram.py`)**:
  flushes L1 D-cache, triggers `PMU_SLEEP_REQ` with `PD_CPU=0`/`PD_TOP=0`/
  `DCDC_SWITCH_PD_EN=0` and `DCM_MODE=1 | XPD_BIAS=1` in both `HP_ACTIVE` and
  `HP_SLEEP`, and spins in LP SRAM with zero Flash/PSRAM accesses until PMU
  signals wakeup or reject.
- **Wakeup sources & sysfs (`/sys/power/p4_*`)**:
  - `p4_wakeup_gpio1` (default `1`): wakes on CST3530 touch INT (`GPIO1` / `LPG1`,
    active-low). Note: `GPIO0` (M5PM1 IRQ) stays low at idle and is not used.
  - `p4_wakeup_timer_ms` (one-shot): arms the calibrated `LP_TIMER` (`0x50112000`)
    for automatic Stage 1 -> Stage 2 (M5PM1 L1 Standby) transition by
    `corep4x-sleepd`.
  - `p4_sleep_mode`: `0` = ICG clock-gate (default), `1` = gate PLLs, `2` = gate
    PLLs + XTAL.
  - `p4_wakeup_cause` (RO): last wakeup source (`gpio1`, `timer`, `reject`, ...).

## 5. CPU frequency scaling (`cpufreq`)

`esp32p4-pm.c` also registers `esp32p4-cpufreq` (`CONFIG_CPU_FREQ=y`, default
governor `ondemand`; `performance`, `powersave`, `userspace` enabled). Both HP
cores share a single CPLL (400 MHz) root clock divider in `HP_SYS_CLKRST`
(`0x500e6004..0x500e600c`), protected by `esp32p4_clkrst_lock`:

| CPU_CLK | `cpu_div` | `mem_div` (`MEM_CLK`) | `sys_div` (`SYS_CLK`) | `apb_div` (`APB_CLK`) |
|---|---|---|---|---|
| 400 MHz | 1 | 2 (200 MHz) | 1 (200 MHz) | 2 (100 MHz) |
| 200 MHz | 2 | 1 (200 MHz) | 1 (200 MHz) | 2 (100 MHz) |

`MEM_CLK` (200 MHz), `SYS_CLK` (200 MHz), `APB_CLK` (100 MHz), and
`SPLL`/`MPLL`/`SYSTIMER`/DCDC voltage stay at their nominal values across both
states (100 MHz is omitted because dropping `MEM_CLK`/`SYS_CLK` to 100 MHz
triggers bus faults under active SMP + PSRAM + MIPI-DSI VDMA traffic). Dividers
update in ESP-IDF `rtc_clk.c` order (MEM->CPU on upscale, CPU->MEM on downscale)
with `SOC_CLK_DIV_UPDATE` handshake. The governor can be switched in the
**Power** tab of `config-x11` / `config-tui` (persisted as `CPU_GOV` in
`/etc/conf.d/corep4x`).
