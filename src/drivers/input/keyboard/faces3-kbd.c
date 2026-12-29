// SPDX-License-Identifier: GPL-2.0-only
/*
 * M5Stack Faces Keyboard3 (SKU: A003-V3, FW v03) I2C keyboard driver.
 *
 * Connected via Faces Bottom3 (A168) on M5Stack CoreP4X Internal I2C (0x08).
 * Architecture adapted from m5stack-tab5-linux tab5-kbd.c:
 *   - Uses Direct mode (reg 0xF0 = 0x01) returning 10-byte raw matrix packets.
 *   - Supports IRQ-driven reads (when DT interrupts is provided) and 40 Hz
 *     polling fallback (when IRQ is not wired/available).
 *   - Keeps the input_dev registered across attach/detach, releases all held
 *     keys on detach or MCU reset, and manages aA / SYM / FN modifier layers
 *     with synthesized KEY_LEFTSHIFT handling.
 */

#include <linux/bits.h>
#include <linux/i2c.h>
#include <linux/input.h>
#include <linux/interrupt.h>
#include <linux/jiffies.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/workqueue.h>

#define FACES3_REG_MODEL_ID	0xd0
#define FACES3_REG_MODE		0xf0
#define FACES3_REG_LED_MODE	0xf1
#define FACES3_REG_FW_VER	0xfe

#define FACES3_MODEL_KEYBOARD3	0x02
#define FACES3_MODE_NORMAL	0x00
#define FACES3_MODE_DIRECT	0x01

#define FACES3_DIRECT_PKT_LEN	10
#define FACES3_ROWS		3
#define FACES3_COLS		10

#define FACES3_MOD_AA		BIT(0)
#define FACES3_MOD_ALT		BIT(1)
#define FACES3_MOD_ENTER	BIT(2)
#define FACES3_MOD_SYM		BIT(3)
#define FACES3_MOD_FN		BIT(4)

#define FACES3_DEFAULT_POLL_MS	25
#define FACES3_WATCH_MS		1000
#define FACES3_DETACH_ERRORS	8
#define FACES3_DOUBLE_TAP_MS	400
#define FACES3_HEALTH_POLLS	40	/* Check mode reg every ~1s */

enum faces3_layer_state {
	LAYER_OFF = 0,
	LAYER_ONESHOT,
	LAYER_LOCKED,
};

struct faces3_key_entry {
	u16 code;
	bool shift;
};

#define K(c)	{ .code = (c), .shift = false }
#define S(c)	{ .code = (c), .shift = true }
#define NONE	{ .code = 0,   .shift = false }

/*
 * Matrix input bit (PA0..PA9) -> logical column of the maps below.
 * Measured on a Faces Keyboard3 (fw v03) by pressing every key in order:
 *   row 0: q..p     = PA9..PA0
 *   row 1: a..l, BS = PA9..PA1, PA0
 *   row 2: z..m     = PA8..PA2, '$' = PA1, '0' = PA9, Space = PA0
 */
static const u8 faces3_bit_to_col[FACES3_ROWS][FACES3_COLS] = {
	{ 9, 8, 7, 6, 5, 4, 3, 2, 1, 0 },
	{ 9, 8, 7, 6, 5, 4, 3, 2, 1, 0 },
	{ 9, 7, 6, 5, 4, 3, 2, 1, 0, 8 },
};

/* Base layer: 3x10 logical matrix (physical left-to-right order) */
static const struct faces3_key_entry faces3_base_map[FACES3_ROWS][FACES3_COLS] = {
	{ K(KEY_Q), K(KEY_W), K(KEY_E), K(KEY_R), K(KEY_T),
	  K(KEY_Y), K(KEY_U), K(KEY_I), K(KEY_O), K(KEY_P) },
	{ K(KEY_A), K(KEY_S), K(KEY_D), K(KEY_F), K(KEY_G),
	  K(KEY_H), K(KEY_J), K(KEY_K), K(KEY_L), K(KEY_BACKSPACE) },
	{ K(KEY_Z), K(KEY_X), K(KEY_C), K(KEY_V), K(KEY_B),
	  K(KEY_N), K(KEY_M), S(KEY_4), K(KEY_0), K(KEY_SPACE) },
};

/* SYM layer: numbers & symbols matching official Keyboard3 §10 */
static const struct faces3_key_entry faces3_sym_map[FACES3_ROWS][FACES3_COLS] = {
	{ S(KEY_3), K(KEY_1), K(KEY_2), K(KEY_3), S(KEY_9),
	  S(KEY_0), S(KEY_MINUS), K(KEY_MINUS), S(KEY_EQUAL), S(KEY_2) },
	{ S(KEY_8), K(KEY_4), K(KEY_5), K(KEY_6), K(KEY_SLASH),
	  S(KEY_SEMICOLON), K(KEY_SEMICOLON), K(KEY_APOSTROPHE), S(KEY_APOSTROPHE), K(KEY_DELETE) },
	{ K(KEY_7), K(KEY_8), K(KEY_9), S(KEY_SLASH), S(KEY_1),
	  K(KEY_COMMA), K(KEY_DOT), NONE, K(KEY_ESC), K(KEY_SPACE) },
};

/* FN layer: brackets/operators + navigation keys (arrows, Tab, Home/End, PgUp/PgDn, Esc) */
static const struct faces3_key_entry faces3_fn_map[FACES3_ROWS][FACES3_COLS] = {
	{ S(KEY_GRAVE), S(KEY_6), S(KEY_7), K(KEY_GRAVE), S(KEY_COMMA),
	  S(KEY_DOT), S(KEY_LEFTBRACE), S(KEY_RIGHTBRACE), K(KEY_LEFTBRACE), K(KEY_RIGHTBRACE) },
	{ S(KEY_BACKSLASH), K(KEY_EQUAL), K(KEY_BACKSLASH), S(KEY_5), K(KEY_ESC),
	  NONE, NONE, K(KEY_UP), K(KEY_INSERT), K(KEY_BACKSPACE) },
	{ K(KEY_TAB), K(KEY_HOME), K(KEY_END), K(KEY_PAGEUP), K(KEY_PAGEDOWN),
	  K(KEY_LEFT), K(KEY_DOWN), K(KEY_RIGHT), K(KEY_0), K(KEY_SPACE) },
};

struct faces3_kbd {
	struct i2c_client *client;
	struct input_dev *input;
	struct delayed_work work;

	unsigned int poll_ms;
	u8 led_base_mode;
	bool alt_as_ctrl;
	bool ignore_checksum;
	bool use_irq;

	bool present;
	unsigned int io_errors;
	unsigned int poll_ticks;

	u16 prev_rows[FACES3_ROWS];
	u8 prev_mod;

	/* Active emitted keycode per matrix slot so release matches press */
	u16 active_code[FACES3_ROWS][FACES3_COLS];
	bool shift_down;
	bool alt_down;
	bool enter_down;

	/* Layer states: aA, SYM, FN */
	enum faces3_layer_state aa_state;
	enum faces3_layer_state sym_state;
	enum faces3_layer_state fn_state;
	bool aa_used_while_held;
	bool sym_used_while_held;
	bool fn_used_while_held;
	unsigned long aa_last_tap;
	unsigned long sym_last_tap;
	unsigned long fn_last_tap;
};

static int faces3_write_reg(struct faces3_kbd *kbd, u8 reg, u8 val)
{
	u8 buf[2] = { reg, val };
	int ret = i2c_master_send(kbd->client, (const char *)buf, sizeof(buf));

	return (ret == sizeof(buf)) ? 0 : (ret < 0 ? ret : -EIO);
}

static int faces3_read_reg(struct faces3_kbd *kbd, u8 reg, u8 *val)
{
	struct i2c_msg msgs[2] = {
		{
			.addr = kbd->client->addr,
			.flags = 0,
			.len = 1,
			.buf = &reg,
		},
		{
			.addr = kbd->client->addr,
			.flags = I2C_M_RD,
			.len = 1,
			.buf = val,
		},
	};
	int ret = i2c_transfer(kbd->client->adapter, msgs, 2);

	return (ret == 2) ? 0 : (ret < 0 ? ret : -EIO);
}

static int faces3_read_direct_pkt(struct faces3_kbd *kbd,
				  u8 pkt[FACES3_DIRECT_PKT_LEN])
{
	int ret = i2c_master_recv(kbd->client, (char *)pkt, FACES3_DIRECT_PKT_LEN);

	return (ret == FACES3_DIRECT_PKT_LEN) ? 0 : (ret < 0 ? ret : -EIO);
}

static void faces3_sync_shift(struct faces3_kbd *kbd, bool need_shift)
{
	if (kbd->shift_down == need_shift)
		return;
	input_report_key(kbd->input, KEY_LEFTSHIFT, need_shift ? 1 : 0);
	kbd->shift_down = need_shift;
}

static void faces3_update_led(struct faces3_kbd *kbd)
{
	u8 mode = kbd->led_base_mode;

	if (!kbd->present)
		return;

	if (kbd->aa_state == LAYER_LOCKED)
		mode = 0x02;
	else if (kbd->aa_state == LAYER_ONESHOT)
		mode = 0x01;
	else if (kbd->sym_state != LAYER_OFF)
		mode = 0x03;
	else if (kbd->fn_state != LAYER_OFF)
		mode = 0x04;

	faces3_write_reg(kbd, FACES3_REG_LED_MODE, mode);
}

static void faces3_release_all(struct faces3_kbd *kbd)
{
	int r, c;
	bool changed = false;

	for (r = 0; r < FACES3_ROWS; r++) {
		for (c = 0; c < FACES3_COLS; c++) {
			u16 code = kbd->active_code[r][c];

			if (code) {
				input_report_key(kbd->input, code, 0);
				kbd->active_code[r][c] = 0;
				changed = true;
			}
		}
		kbd->prev_rows[r] = 0;
	}

	if (kbd->enter_down) {
		input_report_key(kbd->input, KEY_ENTER, 0);
		kbd->enter_down = false;
		changed = true;
	}
	if (kbd->alt_down) {
		input_report_key(kbd->input,
				 kbd->alt_as_ctrl ? KEY_LEFTCTRL : KEY_LEFTALT,
				 0);
		kbd->alt_down = false;
		changed = true;
	}
	if (kbd->shift_down) {
		faces3_sync_shift(kbd, false);
		changed = true;
	}

	kbd->prev_mod = 0;
	kbd->aa_state = LAYER_OFF;
	kbd->sym_state = LAYER_OFF;
	kbd->fn_state = LAYER_OFF;
	kbd->aa_used_while_held = false;
	kbd->sym_used_while_held = false;
	kbd->fn_used_while_held = false;

	if (changed)
		input_sync(kbd->input);
}

static void faces3_clear_other_layers(struct faces3_kbd *kbd, u8 keep_bit)
{
	if (keep_bit != FACES3_MOD_AA)
		kbd->aa_state = LAYER_OFF;
	if (keep_bit != FACES3_MOD_SYM)
		kbd->sym_state = LAYER_OFF;
	if (keep_bit != FACES3_MOD_FN)
		kbd->fn_state = LAYER_OFF;
}

static void faces3_handle_layer_release(struct faces3_kbd *kbd,
					u8 mod_bit,
					enum faces3_layer_state *state,
					bool *used_while_held,
					unsigned long *last_tap)
{
	unsigned long now = jiffies;

	if (*used_while_held) {
		*used_while_held = false;
		return;
	}

	if (*state == LAYER_LOCKED) {
		*state = LAYER_OFF;
	} else if (*state == LAYER_ONESHOT &&
		   time_before_eq(now, *last_tap + msecs_to_jiffies(FACES3_DOUBLE_TAP_MS))) {
		faces3_clear_other_layers(kbd, mod_bit);
		*state = LAYER_LOCKED;
	} else {
		faces3_clear_other_layers(kbd, mod_bit);
		*state = LAYER_ONESHOT;
		*last_tap = now;
	}

	faces3_update_led(kbd);
}

static bool faces3_is_letter(u16 code)
{
	switch (code) {
	case KEY_A: case KEY_B: case KEY_C: case KEY_D: case KEY_E:
	case KEY_F: case KEY_G: case KEY_H: case KEY_I: case KEY_J:
	case KEY_K: case KEY_L: case KEY_M: case KEY_N: case KEY_O:
	case KEY_P: case KEY_Q: case KEY_R: case KEY_S: case KEY_T:
	case KEY_U: case KEY_V: case KEY_W: case KEY_X: case KEY_Y:
	case KEY_Z:
		return true;
	default:
		return false;
	}
}

static void faces3_resolve_key(struct faces3_kbd *kbd, int r, int c,
			       u8 mod_now, struct faces3_key_entry *out)
{
	bool sym_active = (mod_now & FACES3_MOD_SYM) || kbd->sym_state != LAYER_OFF;
	bool fn_active = (mod_now & FACES3_MOD_FN) || kbd->fn_state != LAYER_OFF;
	bool aa_active = (mod_now & FACES3_MOD_AA) || kbd->aa_state != LAYER_OFF;

	if (sym_active) {
		*out = faces3_sym_map[r][c];
		if (mod_now & FACES3_MOD_SYM)
			kbd->sym_used_while_held = true;
		else if (kbd->sym_state == LAYER_ONESHOT) {
			kbd->sym_state = LAYER_OFF;
			faces3_update_led(kbd);
		}
		return;
	}

	if (fn_active) {
		*out = faces3_fn_map[r][c];
		if (mod_now & FACES3_MOD_FN)
			kbd->fn_used_while_held = true;
		else if (kbd->fn_state == LAYER_ONESHOT) {
			kbd->fn_state = LAYER_OFF;
			faces3_update_led(kbd);
		}
		return;
	}

	*out = faces3_base_map[r][c];
	if (aa_active && faces3_is_letter(out->code)) {
		out->shift = true;
		if (mod_now & FACES3_MOD_AA)
			kbd->aa_used_while_held = true;
		else if (kbd->aa_state == LAYER_ONESHOT) {
			kbd->aa_state = LAYER_OFF;
			faces3_update_led(kbd);
		}
	}
}

static void faces3_release_duplicate_code(struct faces3_kbd *kbd, u16 code)
{
	int r, c;

	for (r = 0; r < FACES3_ROWS; r++) {
		for (c = 0; c < FACES3_COLS; c++) {
			if (kbd->active_code[r][c] == code) {
				input_report_key(kbd->input, code, 0);
				kbd->active_code[r][c] = 0;
			}
		}
	}
}

static bool faces3_verify_packet(struct faces3_kbd *kbd,
				 const u8 pkt[FACES3_DIRECT_PKT_LEN])
{
	u8 xsum = 0;
	u8 asum = 0;
	int i;

	if (pkt[0] != FACES3_DIRECT_PKT_LEN)
		return false;

	if (kbd->ignore_checksum)
		return true;

	for (i = 0; i < FACES3_DIRECT_PKT_LEN - 1; i++) {
		xsum ^= pkt[i];
		asum += pkt[i];
	}

	/*
	 * Firmware v03 (verified on hardware): byte 9 is the two's complement
	 * of the byte sum, i.e. all ten bytes sum to 0 mod 256. Example idle
	 * packet: 0a 03 ff 13 ff 23 ff 30 1f 71. XOR/plain-sum are kept only
	 * as fallbacks for other firmware revisions.
	 */
	return (u8)(asum + pkt[9]) == 0 || pkt[9] == xsum || pkt[9] == asum;
}

static void faces3_process_packet(struct faces3_kbd *kbd,
				  const u8 pkt[FACES3_DIRECT_PKT_LEN])
{
	u16 rows_now[FACES3_ROWS];
	u8 mod_now;
	u8 mod_diff;
	int r, c;
	bool synced = false;

	for (r = 0; r < FACES3_ROWS; r++) {
		u16 raw = ((u16)(pkt[1 + r * 2] & 0x03) << 8) | pkt[2 + r * 2];
		u16 hw = (~raw) & 0x03ffu;	/* active low: 1 = pressed */

		rows_now[r] = 0;
		for (c = 0; c < FACES3_COLS; c++)
			if (hw & BIT(c))
				rows_now[r] |= BIT(faces3_bit_to_col[r][c]);
	}
	mod_now = (~pkt[8]) & 0x1fu;
	mod_diff = mod_now ^ kbd->prev_mod;

	/* Handle ALT / CTRL momentary modifier */
	if (mod_diff & FACES3_MOD_ALT) {
		bool down = !!(mod_now & FACES3_MOD_ALT);

		input_report_key(kbd->input,
				 kbd->alt_as_ctrl ? KEY_LEFTCTRL : KEY_LEFTALT,
				 down ? 1 : 0);
		kbd->alt_down = down;
		synced = true;
	}

	/* Handle Enter key in modifier row */
	if (mod_diff & FACES3_MOD_ENTER) {
		bool down = !!(mod_now & FACES3_MOD_ENTER);

		if (down)
			faces3_sync_shift(kbd, false);
		input_report_key(kbd->input, KEY_ENTER, down ? 1 : 0);
		kbd->enter_down = down;
		synced = true;
	}

	/* Handle layer key presses (reset hold-used flag) */
	if ((mod_diff & FACES3_MOD_AA) && (mod_now & FACES3_MOD_AA))
		kbd->aa_used_while_held = false;
	if ((mod_diff & FACES3_MOD_SYM) && (mod_now & FACES3_MOD_SYM))
		kbd->sym_used_while_held = false;
	if ((mod_diff & FACES3_MOD_FN) && (mod_now & FACES3_MOD_FN))
		kbd->fn_used_while_held = false;

	/* Process 3x10 matrix releases first, then presses */
	for (r = 0; r < FACES3_ROWS; r++) {
		u16 released = kbd->prev_rows[r] & ~rows_now[r];

		for (c = 0; c < FACES3_COLS; c++) {
			if (!(released & BIT(c)))
				continue;
			if (kbd->active_code[r][c]) {
				input_report_key(kbd->input,
						 kbd->active_code[r][c], 0);
				kbd->active_code[r][c] = 0;
				synced = true;
			}
		}
	}

	for (r = 0; r < FACES3_ROWS; r++) {
		u16 pressed = rows_now[r] & ~kbd->prev_rows[r];

		for (c = 0; c < FACES3_COLS; c++) {
			struct faces3_key_entry entry;

			if (!(pressed & BIT(c)))
				continue;
			faces3_resolve_key(kbd, r, c, mod_now, &entry);
			if (!entry.code)
				continue;
			faces3_release_duplicate_code(kbd, entry.code);
			faces3_sync_shift(kbd, entry.shift);
			input_report_key(kbd->input, entry.code, 1);
			kbd->active_code[r][c] = entry.code;
			synced = true;
		}
		kbd->prev_rows[r] = rows_now[r];
	}

	/* Handle layer key releases (tap / double-tap lock transitions) */
	if ((mod_diff & FACES3_MOD_AA) && !(mod_now & FACES3_MOD_AA))
		faces3_handle_layer_release(kbd, FACES3_MOD_AA, &kbd->aa_state,
					    &kbd->aa_used_while_held,
					    &kbd->aa_last_tap);
	if ((mod_diff & FACES3_MOD_SYM) && !(mod_now & FACES3_MOD_SYM))
		faces3_handle_layer_release(kbd, FACES3_MOD_SYM, &kbd->sym_state,
					    &kbd->sym_used_while_held,
					    &kbd->sym_last_tap);
	if ((mod_diff & FACES3_MOD_FN) && !(mod_now & FACES3_MOD_FN))
		faces3_handle_layer_release(kbd, FACES3_MOD_FN, &kbd->fn_state,
					    &kbd->fn_used_while_held,
					    &kbd->fn_last_tap);

	/* Drop synthesized Shift once no matrix key is held */
	if (kbd->shift_down) {
		bool any_held = false;

		for (r = 0; r < FACES3_ROWS; r++)
			if (rows_now[r])
				any_held = true;
		if (!any_held) {
			faces3_sync_shift(kbd, false);
			synced = true;
		}
	}

	kbd->prev_mod = mod_now;

	if (synced)
		input_sync(kbd->input);
}

static int faces3_configure(struct faces3_kbd *kbd)
{
	u8 model = 0;
	u8 fw = 0;
	int ret;

	ret = faces3_read_reg(kbd, FACES3_REG_MODEL_ID, &model);
	if (ret)
		return ret;
	if (model != FACES3_MODEL_KEYBOARD3)
		return -ENODEV;

	ret = faces3_read_reg(kbd, FACES3_REG_FW_VER, &fw);
	if (ret)
		return ret;

	ret = faces3_write_reg(kbd, FACES3_REG_MODE, FACES3_MODE_DIRECT);
	if (ret)
		return ret;

	faces3_write_reg(kbd, FACES3_REG_LED_MODE, kbd->led_base_mode);
	dev_info(&kbd->client->dev,
		 "Faces Keyboard3 attached (model=0x%02x fw=0x%02x, Direct mode)\n",
		 model, fw);
#ifdef CONFIG_SOC_ESP32P4
	{
		/* LP SRAM boot breadcrumb (arch/riscv/kernel/esp32p4_debug.c). */
		extern void p4_boot_crumb(unsigned int stage);

		p4_boot_crumb(0x80);
	}
#endif
	return 0;
}

static void faces3_poll_once(struct faces3_kbd *kbd)
{
	u8 pkt[FACES3_DIRECT_PKT_LEN];
	u8 mode = 0;
	int ret;

	if (!kbd->present) {
		if (!faces3_configure(kbd)) {
			kbd->present = true;
			kbd->io_errors = 0;
			kbd->poll_ticks = 0;
		}
		return;
	}

	/* Periodic brown-out / reset check: verify MCU is still in Direct mode */
	if (++kbd->poll_ticks >= FACES3_HEALTH_POLLS) {
		kbd->poll_ticks = 0;
		ret = faces3_read_reg(kbd, FACES3_REG_MODE, &mode);
		if (ret) {
			if (++kbd->io_errors >= FACES3_DETACH_ERRORS) {
				dev_info(&kbd->client->dev,
					 "Faces Keyboard3 detached\n");
				faces3_release_all(kbd);
				kbd->present = false;
			}
			return;
		}
		if (mode != FACES3_MODE_DIRECT) {
			dev_warn(&kbd->client->dev,
				 "Faces Keyboard3 reset detected (mode=0x%02x), reconfiguring\n",
				 mode);
			faces3_release_all(kbd);
			if (faces3_configure(kbd))
				kbd->present = false;
			return;
		}
	}

	ret = faces3_read_direct_pkt(kbd, pkt);
	if (ret) {
		if (++kbd->io_errors >= FACES3_DETACH_ERRORS) {
			dev_info(&kbd->client->dev, "Faces Keyboard3 detached\n");
			faces3_release_all(kbd);
			kbd->present = false;
		}
		return;
	}

	kbd->io_errors = 0;
	if (!faces3_verify_packet(kbd, pkt))
		return;

	faces3_process_packet(kbd, pkt);
}

static void faces3_work_fn(struct work_struct *work)
{
	struct faces3_kbd *kbd = container_of(work, struct faces3_kbd, work.work);
	unsigned int next_ms;

	faces3_poll_once(kbd);

	next_ms = kbd->present ? kbd->poll_ms : FACES3_WATCH_MS;
	schedule_delayed_work(&kbd->work, msecs_to_jiffies(next_ms));
}

static irqreturn_t faces3_irq_thread(int irq, void *dev_id)
{
	struct faces3_kbd *kbd = dev_id;

	faces3_poll_once(kbd);
	return IRQ_HANDLED;
}

static ssize_t present_show(struct device *dev, struct device_attribute *attr,
			    char *buf)
{
	struct faces3_kbd *kbd = i2c_get_clientdata(to_i2c_client(dev));

	return sysfs_emit(buf, "%u\n", kbd->present ? 1 : 0);
}
static DEVICE_ATTR_RO(present);

static struct attribute *faces3_attrs[] = {
	&dev_attr_present.attr,
	NULL,
};
ATTRIBUTE_GROUPS(faces3);

static void faces3_register_keybits(struct input_dev *input)
{
	int r, c;

	__set_bit(EV_KEY, input->evbit);
	__set_bit(EV_REP, input->evbit);

	__set_bit(KEY_LEFTSHIFT, input->keybit);
	__set_bit(KEY_LEFTALT, input->keybit);
	__set_bit(KEY_LEFTCTRL, input->keybit);
	__set_bit(KEY_ENTER, input->keybit);

	for (r = 0; r < FACES3_ROWS; r++) {
		for (c = 0; c < FACES3_COLS; c++) {
			if (faces3_base_map[r][c].code)
				__set_bit(faces3_base_map[r][c].code, input->keybit);
			if (faces3_sym_map[r][c].code)
				__set_bit(faces3_sym_map[r][c].code, input->keybit);
			if (faces3_fn_map[r][c].code)
				__set_bit(faces3_fn_map[r][c].code, input->keybit);
		}
	}
}

static int faces3_kbd_probe(struct i2c_client *client)
{
	struct faces3_kbd *kbd;
	u32 val;
	int ret;

	kbd = devm_kzalloc(&client->dev, sizeof(*kbd), GFP_KERNEL);
	if (!kbd)
		return -ENOMEM;

	kbd->client = client;
	kbd->poll_ms = FACES3_DEFAULT_POLL_MS;
	if (!device_property_read_u32(&client->dev, "m5stack,poll-interval-ms", &val) &&
	    val >= 5 && val <= 500)
		kbd->poll_ms = val;
	if (!device_property_read_u32(&client->dev, "m5stack,led-mode", &val))
		kbd->led_base_mode = val & 0xff;
	kbd->alt_as_ctrl = device_property_read_bool(&client->dev, "m5stack,alt-as-ctrl");
	kbd->ignore_checksum = device_property_read_bool(&client->dev, "m5stack,ignore-checksum");

	kbd->input = devm_input_allocate_device(&client->dev);
	if (!kbd->input)
		return -ENOMEM;

	kbd->input->name = "M5Stack Faces Keyboard3";
	kbd->input->phys = "i2c/faces3-kbd";
	kbd->input->id.bustype = BUS_I2C;
	kbd->input->id.vendor = 0x303a;
	kbd->input->id.product = 0x0003;
	kbd->input->id.version = 0x0003;
	faces3_register_keybits(kbd->input);

	ret = input_register_device(kbd->input);
	if (ret)
		return ret;

	i2c_set_clientdata(client, kbd);
	INIT_DELAYED_WORK(&kbd->work, faces3_work_fn);

	if (client->irq > 0) {
		ret = devm_request_threaded_irq(&client->dev, client->irq,
						NULL, faces3_irq_thread,
						IRQF_TRIGGER_FALLING | IRQF_ONESHOT,
						"faces3-kbd", kbd);
		if (!ret)
			kbd->use_irq = true;
	}

	/* Perform initial probe and schedule watch/poll loop */
	schedule_delayed_work(&kbd->work, 0);
	return 0;
}

static void faces3_kbd_remove(struct i2c_client *client)
{
	struct faces3_kbd *kbd = i2c_get_clientdata(client);

	cancel_delayed_work_sync(&kbd->work);
	faces3_release_all(kbd);
}

static const struct of_device_id faces3_kbd_of_match[] = {
	{ .compatible = "m5stack,faces-keyboard3" },
	{ }
};
MODULE_DEVICE_TABLE(of, faces3_kbd_of_match);

static const struct i2c_device_id faces3_kbd_id[] = {
	{ "faces3-kbd" },
	{ }
};
MODULE_DEVICE_TABLE(i2c, faces3_kbd_id);

static struct i2c_driver faces3_kbd_driver = {
	.driver = {
		.name = "faces3-kbd",
		.of_match_table = faces3_kbd_of_match,
		.dev_groups = faces3_groups,
	},
	.probe = faces3_kbd_probe,
	.remove = faces3_kbd_remove,
	.id_table = faces3_kbd_id,
};
module_i2c_driver(faces3_kbd_driver);

MODULE_AUTHOR("CoreP4X Linux Team");
MODULE_DESCRIPTION("M5Stack Faces Keyboard3 (A003-V3) Direct-mode I2C keyboard driver");
MODULE_LICENSE("GPL");
