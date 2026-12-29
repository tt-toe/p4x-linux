# 05. Faces Keyboard3 Driver (`src/drivers/input/keyboard/faces3-kbd.c`)

Linux `input_dev` driver for the Faces Keyboard3 (A003-V3, firmware v03). The
keyboard sits on I2C0 at `0x08`, reached through the Faces Bottom3 (M5-Bus
pins 17/18). The design follows the Tab5 keyboard driver: layer state machine,
synthesized Shift, hot-plug handling.

## 1. Behavior summary

| Item | Implementation |
|---|---|
| Mode | Direct mode (`0xF0 = 0x01`): raw 10-byte matrix packets |
| Acquisition | threaded IRQ if DT `interrupts` is set, else polling (`m5stack,poll-interval-ms`, DTS uses 25 ms) |
| Hot-plug | `input_dev` always registered; when absent, probe `0xD0`/`0xFE` at 1 Hz; 8 consecutive I/O errors -> detach and release all keys; `present` sysfs attribute |
| MCU reset | if `0xF0` reads back as anything other than `0x01`, release all keys and re-enter Direct mode |
| LED | command `0xF1`, LED mode from `m5stack,led-mode` / layer state |
| ALT | `KEY_LEFTALT`, or `KEY_LEFTCTRL` with `m5stack,alt-as-ctrl` (set in the CoreP4X DTS so Ctrl-C/D/Z work) |

## 2. Firmware v03 protocol

| Reg | R/W | Len | Content |
|---|---|---|---|
| `0xD0` | R | 1 | device type (Keyboard3 = `0x02`) |
| `0xE0..0xEB` | R | 12 | STM32 UID |
| `0xF0` | R/W | 1 | mode: `0x00` normal, `0x01` Direct |
| `0xF1` | R/W | 1 | LED mode |
| `0xFE` | R | 1 | firmware version (`0x03`) |
| `0xFF` | R/W | 1 | I2C address (default `0x08`) |

### 2.1 Direct-mode packet (10 bytes)

| Offset | Content |
|---|---|
| 0 | length, always `0x0A` |
| 1-2 | row 0: `hi[7]` = change, `hi[6:4]` = 0, `raw10 = ((hi & 3) << 8) \| lo` |
| 3-4 | row 1 (`hi[6:4]` = 1) |
| 5-6 | row 2 (`hi[6:4]` = 2) |
| 7-8 | modifier row (`hi[6:4]` = 3), low 5 bits |
| 9 | checksum: two's complement of the byte sum, so bytes 0..9 sum to 0 mod 256 |

- Bit level: `0` = pressed, `1` = released.
- With no pending event the read returns all `0x00`; ignore it.
- Idle example: `0a 03 ff 13 ff 23 ff 30 1f 71`.
- Modifier bits: bit0 `aA`, bit1 `ALT`, bit2 `Enter`, bit3 `SYM`, bit4 `FN`.

### 2.2 PA bit -> physical column (`faces3_bit_to_col`)

Row bits are not in physical left-to-right order:

| Row | Physical order -> PA bit |
|---|---|
| 0 | `q w e r t y u i o p` -> PA9..PA0 |
| 1 | `a s d f g h j k l` -> PA9..PA1, Backspace -> PA0 |
| 2 | `z x c v b n m` -> PA8..PA2, `$` -> PA1, `0` -> PA9, Space -> PA0 |

## 3. Key layers

Physical matrix (logical columns 0..9):

| Row | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 |
|---|---|---|---|---|---|---|---|---|---|---|
| 0 | Q | W | E | R | T | Y | U | I | O | P |
| 1 | A | S | D | F | G | H | J | K | L | BS |
| 2 | Z | X | C | V | B | N | M | $ | 0 | Space |

| Layer | Row 0 | Row 1 | Row 2 |
|---|---|---|---|
| SYM | `# 1 2 3 ( ) _ - + @` | `* 4 5 6 / : ; ' " Delete` | `7 8 9 ? ! , .` (none) `Esc Space` |
| FN | `` ~ ^ & ` < > { } [ ] `` | `\| = \ % Esc` (none) (none) `Up Insert BS` | `Tab Home End PgUp PgDn Left Down Right 0 Space` |

- `aA`, `SYM` and `FN` each support three states: hold (active while held), single tap
  (one-shot for the next key), and double tap within 400 ms (lock until the next tap).
  Activating one layer clears the others.
- The driver emits keycodes, so for characters that need Shift (`A`, `!`,
  `{`, ...) it brackets the key with `KEY_LEFTSHIFT`. Shift follows the most recent key,
  so overlapping presses (holding `(` while typing `f`) do not capitalize the next key.
- The layer tables are `faces3_base_map`, `faces3_sym_map` and `faces3_fn_map`.
  Update the host tests whenever a table changes.

## 4. Host unit tests (`make test`)

`tests/test-faces3-kbd.py` builds `src/drivers/input/keyboard/faces3-kbd.c`
against `tests/faces3-kbd/kstub.h` and runs `tests/faces3-kbd/harness.c`. The
harness MCU model generates packets with the real bit order and checksum.
The test runs at HZ = 100, 250 and 1000 and covers:

1. probe, model/firmware check, Direct-mode entry
2. every key press/release with the expected keycode and Shift state
3. `aA` hold / one-shot / double-tap lock and overlapping presses
4. SYM and FN layers
5. hot-plug detach/re-attach and forced key release
6. MCU reset recovery
7. replay of captured hardware packets
