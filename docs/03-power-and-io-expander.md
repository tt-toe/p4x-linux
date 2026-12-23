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
  `VIN (0x24/0x25)`, `5VINOUT (0x26/0x27)` (mV, 12-bit LE).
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
