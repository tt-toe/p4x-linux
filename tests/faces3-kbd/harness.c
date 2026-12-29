/* SPDX-License-Identifier: GPL-2.0-only */
/* Host unit test harness for M5Stack Faces Keyboard3 (faces3-kbd.c) */

#include "kstub.h"

unsigned long jiffies = 1000;

/* Simulated Faces Keyboard3 (A003-V3, FW v03) MCU model */
struct mcu_model {
	bool attached;
	u8 model_id;
	u8 fw_ver;
	u8 mode;
	u8 led_mode;
	u16 pressed_rows[3]; /* 1 = pressed */
	u8 pressed_mod;      /* 1 = pressed */
	bool alt_as_ctrl;
	const u8 *raw_pkt;   /* non-NULL: replay a captured hardware packet */
};

static struct mcu_model g_mcu;

/* Logical column -> PA bit, as measured on hardware (inverse of the driver). */
static const unsigned char faces3_hw_bit[3][10] = {
	{ 9, 8, 7, 6, 5, 4, 3, 2, 1, 0 },
	{ 9, 8, 7, 6, 5, 4, 3, 2, 1, 0 },
	{ 8, 7, 6, 5, 4, 3, 2, 1, 9, 0 },
};

struct key_ev {
	unsigned int code;
	int value;
};

#define MAX_EVENTS 512
static struct key_ev g_events[MAX_EVENTS];
static int g_ev_count;

void input_report_key(struct input_dev *dev, unsigned int code, int value)
{
	(void)dev;
	if (g_ev_count < MAX_EVENTS) {
		g_events[g_ev_count].code = code;
		g_events[g_ev_count].value = value;
		g_ev_count++;
	}
}

void input_sync(struct input_dev *dev)
{
	(void)dev;
}

int device_property_read_u32(struct device *dev, const char *propname, u32 *val)
{
	(void)dev;
	if (strcmp(propname, "m5stack,poll-interval-ms") == 0) {
		*val = 25;
		return 0;
	}
	if (strcmp(propname, "m5stack,led-mode") == 0) {
		*val = 0;
		return 0;
	}
	return -EINVAL;
}

bool device_property_read_bool(struct device *dev, const char *propname)
{
	(void)dev;
	if (strcmp(propname, "m5stack,alt-as-ctrl") == 0)
		return g_mcu.alt_as_ctrl;
	return false;
}

int i2c_master_send(const struct i2c_client *client, const char *buf, int count)
{
	const u8 *b = (const u8 *)buf;

	(void)client;
	if (!g_mcu.attached)
		return -ENXIO;
	if (count == 2) {
		if (b[0] == 0xf0)
			g_mcu.mode = b[1];
		else if (b[0] == 0xf1)
			g_mcu.led_mode = b[1];
	}
	return count;
}

int i2c_transfer(struct i2c_adapter *adap, struct i2c_msg *msgs, int num)
{
	u8 reg;

	(void)adap;
	if (!g_mcu.attached)
		return -ENXIO;
	if (num != 2 || msgs[0].len != 1 || msgs[1].len != 1)
		return -EINVAL;

	reg = msgs[0].buf[0];
	switch (reg) {
	case 0xd0:
		msgs[1].buf[0] = g_mcu.model_id;
		break;
	case 0xf0:
		msgs[1].buf[0] = g_mcu.mode;
		break;
	case 0xf1:
		msgs[1].buf[0] = g_mcu.led_mode;
		break;
	case 0xfe:
		msgs[1].buf[0] = g_mcu.fw_ver;
		break;
	default:
		msgs[1].buf[0] = 0;
		break;
	}
	return 2;
}

int i2c_master_recv(const struct i2c_client *client, char *buf, int count)
{
	u8 *p = (u8 *)buf;
	u8 sum = 0;
	int r, i;

	(void)client;
	if (!g_mcu.attached)
		return -ENXIO;
	if (count != 10)
		return -EINVAL;
	if (g_mcu.raw_pkt) {
		/* Replay a packet captured from real hardware. */
		memcpy(p, g_mcu.raw_pkt, 10);
		return 10;
	}

	p[0] = 0x0a;
	for (r = 0; r < 3; r++) {
		u16 hw = 0, raw;
		int c;

		/* pressed_rows is in logical columns; emit the real PA bit order. */
		for (c = 0; c < 10; c++)
			if (g_mcu.pressed_rows[r] & (1u << c))
				hw |= 1u << faces3_hw_bit[r][c];
		raw = (~hw) & 0x03ffu;

		p[1 + r * 2] = (u8)((r << 4) | ((raw >> 8) & 0x03));
		p[2 + r * 2] = (u8)(raw & 0xff);
	}
	p[7] = 0x30;
	/* Real firmware v03: modifier byte uses bits 4:0 only (idle 0x1f). */
	p[8] = (u8)((~g_mcu.pressed_mod) & 0x1f);
	/* Real firmware v03: two's complement of the byte sum. */
	for (i = 0; i < 9; i++)
		sum += p[i];
	p[9] = (u8)-sum;
	return 10;
}

#include "faces3-kbd.c"

static void step_work(struct faces3_kbd *kbd, unsigned int ms)
{
	jiffies += msecs_to_jiffies(ms);
	faces3_work_fn(&kbd->work.work);
}

static void clear_events(void)
{
	g_ev_count = 0;
}

static void expect_true(bool cond, const char *msg)
{
	if (!cond) {
		fprintf(stderr, "FAIL (HZ=%d): %s\n", TEST_HZ, msg);
		exit(1);
	}
}

static bool has_event(unsigned int code, int val)
{
	int i;

	for (i = 0; i < g_ev_count; i++) {
		if (g_events[i].code == code && g_events[i].value == val)
			return true;
	}
	return false;
}

int main(void)
{
	struct i2c_adapter adap = { 0 };
	struct i2c_client client = { .addr = 0x08, .irq = 0, .adapter = &adap };
	struct faces3_kbd *kbd;
	int i;

	memset(&g_mcu, 0, sizeof(g_mcu));
	g_mcu.attached = false;
	g_mcu.model_id = FACES3_MODEL_KEYBOARD3;
	g_mcu.fw_ver = 0x03;
	g_mcu.mode = FACES3_MODE_NORMAL;
	g_mcu.alt_as_ctrl = true;

	expect_true(_test_drv->probe(&client) == 0, "probe succeeds even detached");
	kbd = i2c_get_clientdata(&client);

	/* 1. Detached at boot -> stays not present */
	step_work(kbd, 25);
	expect_true(!kbd->present, "detached initially");

	/* 2. Hotplug attach -> switches MCU to Direct mode */
	g_mcu.attached = true;
	step_work(kbd, 1000);
	expect_true(kbd->present, "detected on attach");
	expect_true(g_mcu.mode == FACES3_MODE_DIRECT, "MCU switched to Direct mode");

	/* 3. Basic letter 'a' press/release */
	clear_events();
	g_mcu.pressed_rows[1] = BIT(0); /* A */
	step_work(kbd, 25);
	expect_true(has_event(KEY_A, 1) && !has_event(KEY_LEFTSHIFT, 1),
		    "lowercase 'a' without shift");
	g_mcu.pressed_rows[1] = 0;
	step_work(kbd, 25);
	expect_true(has_event(KEY_A, 0), "release 'a'");

	/* 4. aA one-shot -> next letter uppercase, then auto-clears */
	clear_events();
	g_mcu.pressed_mod = FACES3_MOD_AA;
	step_work(kbd, 25);
	g_mcu.pressed_mod = 0;
	step_work(kbd, 25);
	expect_true(kbd->aa_state == LAYER_ONESHOT, "aA one-shot armed");
	expect_true(g_mcu.led_mode == 0x01, "LED mode indicates one-shot");

	g_mcu.pressed_rows[0] = BIT(0); /* Q */
	step_work(kbd, 25);
	expect_true(has_event(KEY_LEFTSHIFT, 1) && has_event(KEY_Q, 1),
		    "uppercase 'Q' with synthesized shift");
	expect_true(kbd->aa_state == LAYER_OFF, "one-shot cleared after letter");
	g_mcu.pressed_rows[0] = 0;
	step_work(kbd, 25);
	expect_true(has_event(KEY_LEFTSHIFT, 0), "shift released after key up");

	/* 5. aA double-tap lock & unlock */
	g_mcu.pressed_mod = FACES3_MOD_AA;
	step_work(kbd, 25);
	g_mcu.pressed_mod = 0;
	step_work(kbd, 50);
	g_mcu.pressed_mod = FACES3_MOD_AA;
	step_work(kbd, 25);
	g_mcu.pressed_mod = 0;
	step_work(kbd, 50);
	expect_true(kbd->aa_state == LAYER_LOCKED, "aA double-tap enters lock");
	expect_true(g_mcu.led_mode == 0x02, "LED mode indicates locked");

	/* Unlock with one more tap */
	g_mcu.pressed_mod = FACES3_MOD_AA;
	step_work(kbd, 25);
	g_mcu.pressed_mod = 0;
	step_work(kbd, 25);
	expect_true(kbd->aa_state == LAYER_OFF, "single tap unlocks aA");

	/* 6. Overlapping '(' (SYM+T) then 'f' -> shift drops for 'f' */
	clear_events();
	g_mcu.pressed_mod = FACES3_MOD_SYM;
	g_mcu.pressed_rows[0] = BIT(4); /* T -> '(' = Shift+9 */
	step_work(kbd, 25);
	expect_true(has_event(KEY_LEFTSHIFT, 1) && has_event(KEY_9, 1),
		    "SYM+T emits '('");
	clear_events();
	g_mcu.pressed_mod = 0; /* Release SYM while T still held, then press F */
	g_mcu.pressed_rows[1] = BIT(3); /* F */
	step_work(kbd, 25);
	expect_true(has_event(KEY_LEFTSHIFT, 0) && has_event(KEY_F, 1),
		    "overlapping 'f' drops shift before KEY_F");
	g_mcu.pressed_rows[0] = 0;
	g_mcu.pressed_rows[1] = 0;
	step_work(kbd, 25);

	/* 6b. SYM + 0 -> KEY_ESC */
	clear_events();
	g_mcu.pressed_mod = FACES3_MOD_SYM;
	g_mcu.pressed_rows[2] = BIT(8); /* 0 -> ESC */
	step_work(kbd, 25);
	expect_true(has_event(KEY_ESC, 1) && !has_event(KEY_LEFTSHIFT, 1),
		    "SYM+0 emits KEY_ESC");
	g_mcu.pressed_rows[2] = 0;
	g_mcu.pressed_mod = 0;
	step_work(kbd, 25);

	/* 7. FN navigation: K+FN -> KEY_UP, Z+FN -> KEY_TAB, G+FN -> KEY_ESC */
	clear_events();
	g_mcu.pressed_mod = FACES3_MOD_FN;
	g_mcu.pressed_rows[1] = BIT(7); /* K */
	step_work(kbd, 25);
	expect_true(has_event(KEY_UP, 1), "FN+K emits KEY_UP");
	g_mcu.pressed_rows[1] = 0;
	g_mcu.pressed_rows[2] = BIT(0); /* Z */
	step_work(kbd, 25);
	expect_true(has_event(KEY_TAB, 1), "FN+Z emits KEY_TAB");
	g_mcu.pressed_rows[2] = 0;
	g_mcu.pressed_rows[1] = BIT(4); /* G */
	step_work(kbd, 25);
	expect_true(has_event(KEY_ESC, 1), "FN+G emits KEY_ESC");
	g_mcu.pressed_rows[1] = 0;
	g_mcu.pressed_mod = 0;
	step_work(kbd, 25);

	/* 8. Enter and ALT (mapped to LEFTCTRL via alt_as_ctrl) */
	clear_events();
	g_mcu.pressed_mod = FACES3_MOD_ALT | FACES3_MOD_ENTER;
	step_work(kbd, 25);
	expect_true(has_event(KEY_LEFTCTRL, 1) && has_event(KEY_ENTER, 1),
		    "ALT->CTRL and ENTER work");
	g_mcu.pressed_mod = 0;
	step_work(kbd, 25);

	/*
	 * 8b. Packets captured from a real Faces Keyboard3 (fw v03) on CoreP4X.
	 * Checksum = two's complement of the byte sum; a no-event read returns
	 * all zeros and must be ignored.
	 */
	{
		static const u8 hw_idle[10] = { 0x0a, 0x03, 0xff, 0x13, 0xff, 0x23, 0xff, 0x30, 0x1f, 0x71 };
		static const u8 hw_f[10]    = { 0x0a, 0x03, 0xff, 0x13, 0xf7, 0x23, 0xff, 0x30, 0x1f, 0x79 };
		static const u8 hw_fg[10]   = { 0x0a, 0x03, 0xff, 0x13, 0xe7, 0x23, 0xff, 0x30, 0x1f, 0x89 };
		static const u8 hw_o[10]    = { 0x0a, 0x02, 0xff, 0x13, 0xff, 0x23, 0xff, 0x30, 0x1f, 0x72 };
		static const u8 hw_none[10] = { 0 };

		clear_events();
		g_mcu.raw_pkt = hw_none;
		step_work(kbd, 25);
		expect_true(g_ev_count == 0, "hw: all-zero no-event read is ignored");
		g_mcu.raw_pkt = hw_f;
		step_work(kbd, 25);
		expect_true(has_event(KEY_J, 1), "hw: row1 PA3 is J");
		g_mcu.raw_pkt = hw_fg;
		step_work(kbd, 25);
		expect_true(has_event(KEY_H, 1), "hw: row1 PA4 is H");
		g_mcu.raw_pkt = hw_idle;
		step_work(kbd, 25);
		expect_true(has_event(KEY_J, 0) && has_event(KEY_H, 0),
			    "hw: captured idle packet releases J and H");
		clear_events();
		g_mcu.raw_pkt = hw_o;
		step_work(kbd, 25);
		expect_true(has_event(KEY_W, 1), "hw: row0 PA8 is W");
		g_mcu.raw_pkt = hw_idle;
		step_work(kbd, 25);
		expect_true(has_event(KEY_W, 0), "hw: W released");
		g_mcu.raw_pkt = NULL;
		step_work(kbd, 25);
	}

	/*
	 * 8c. Full key order measured on hardware (every key pressed once, in
	 * label order) -> (row, PA bit). Replayed as raw packets.
	 */
	{
		static const struct { int row, bit; unsigned int code; } hw_map[] = {
			{0,9,KEY_Q},{0,8,KEY_W},{0,7,KEY_E},{0,6,KEY_R},{0,5,KEY_T},
			{0,4,KEY_Y},{0,3,KEY_U},{0,2,KEY_I},{0,1,KEY_O},{0,0,KEY_P},
			{1,9,KEY_A},{1,8,KEY_S},{1,7,KEY_D},{1,6,KEY_F},{1,5,KEY_G},
			{1,4,KEY_H},{1,3,KEY_J},{1,2,KEY_K},{1,1,KEY_L},{1,0,KEY_BACKSPACE},
			{2,8,KEY_Z},{2,7,KEY_X},{2,6,KEY_C},{2,5,KEY_V},{2,4,KEY_B},
			{2,3,KEY_N},{2,2,KEY_M},{2,1,KEY_4 /* '$' = Shift+4 */},
			{2,9,KEY_0},{2,0,KEY_SPACE},
		};
		static u8 pkt[10];
		unsigned int k;

		for (k = 0; k < sizeof(hw_map) / sizeof(hw_map[0]); k++) {
			u8 sum = 0;
			int r, i;

			for (r = 0; r < 3; r++) {
				u16 raw = 0x3ff;

				if (r == hw_map[k].row)
					raw &= ~(1u << hw_map[k].bit);
				pkt[1 + r * 2] = (u8)((r << 4) | (raw >> 8));
				pkt[2 + r * 2] = (u8)raw;
			}
			pkt[0] = 0x0a; pkt[7] = 0x30; pkt[8] = 0x1f;
			for (i = 0; i < 9; i++)
				sum += pkt[i];
			pkt[9] = (u8)-sum;

			clear_events();
			g_mcu.raw_pkt = pkt;
			step_work(kbd, 25);
			if (!has_event(hw_map[k].code, 1)) {
				fprintf(stderr, "row %d PA%d expected code %u\n",
					hw_map[k].row, hw_map[k].bit, hw_map[k].code);
				expect_true(false, "hw: measured key map");
			}
			/* release */
			{
				static const u8 idle[10] = { 0x0a, 0x03, 0xff, 0x13, 0xff, 0x23, 0xff, 0x30, 0x1f, 0x71 };
				g_mcu.raw_pkt = idle;
				step_work(kbd, 25);
			}
		}
		g_mcu.raw_pkt = NULL;
		step_work(kbd, 25);
	}

	/* 9. Brown-out reset detection: MCU drops back to Normal mode */
	g_mcu.mode = FACES3_MODE_NORMAL;
	g_mcu.pressed_rows[0] = BIT(1); /* W held during reset */
	step_work(kbd, 25);
	clear_events();
	for (i = 0; i < FACES3_HEALTH_POLLS + 2; i++)
		step_work(kbd, 25);
	expect_true(g_mcu.mode == FACES3_MODE_DIRECT,
		    "driver reconfigures Direct mode after MCU reset");
	expect_true(has_event(KEY_W, 0), "held key released on MCU reset");
	g_mcu.pressed_rows[0] = 0;
	step_work(kbd, 25);

	/* 10. Detach while key held -> releases all keys after 8 errors */
	g_mcu.pressed_rows[0] = BIT(2); /* E */
	step_work(kbd, 25);
	clear_events();
	g_mcu.attached = false;
	for (i = 0; i < FACES3_DETACH_ERRORS; i++)
		step_work(kbd, 25);
	expect_true(!kbd->present, "detached after consecutive I/O errors");
	expect_true(has_event(KEY_E, 0), "held key released on detach");

	_test_drv->remove(&client);
	printf("PASS: faces3-kbd host unit tests (HZ=%d)\n", TEST_HZ);
	return 0;
}
