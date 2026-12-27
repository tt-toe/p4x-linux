// SPDX-License-Identifier: GPL-2.0-only
/*
 * Hynitron CST3530 capacitive multitouch driver for M5Stack CoreP4X.
 *
 * I2C address 0x58 on Internal I2C0, 480x480 resolution, up to 5 points.
 * Reset controlled by M5IOE1 PYG8; supports threaded IRQ or polling fallback.
 *
 * Unlike the CST328 (16-bit registers, report at 0xd000), the CST3530 has 32-bit
 * register addresses, and a command is a write of the address alone. It returns
 * 0xff for every read until the init commands were sent. Protocol as in M5GFX
 * Touch_CST3530.
 */

#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/input.h>
#include <linux/input/mt.h>
#include <linux/input/touchscreen.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/of.h>

#define CST3530_MAX_POINTS	5
#define CST3530_REG_REPORT	0xd0070000
#define CST3530_CMD_REPORT_DONE	0xd00002ab
#define CST3530_POINT_LEN	5
#define CST3530_HEAD_LEN	9	/* 4 bytes, then the first record */
#define CST3530_REPORT_MAX	50
#define CST3530_POLL_MS		20
#define CST3530_REINIT_REPORTS	50	/* one try per second when polling */

struct cst3530_ts {
	struct i2c_client *client;
	struct input_dev *input;
	struct touchscreen_properties prop;
	struct gpio_desc *reset_gpio;
	unsigned int bad_reports;
};

static int cst3530_command(struct cst3530_ts *ts, u32 cmd)
{
	__be32 reg = cpu_to_be32(cmd);
	int ret = i2c_master_send(ts->client, (char *)&reg, sizeof(reg));

	return ret == sizeof(reg) ? 0 : (ret < 0 ? ret : -EIO);
}

static int cst3530_init_chip(struct cst3530_ts *ts)
{
	static const struct {
		u32 cmd;
		unsigned int delay_ms;
	} seq[] = {
		{ 0xd0000400, 20 },
		{ 0xd0000400, 20 },
		{ 0xd0000000, 0 },
		{ 0xd0000c00, 0 },
		{ 0xd0000100, 0 },
	};
	int i, ret;

	for (i = 0; i < ARRAY_SIZE(seq); i++) {
		ret = cst3530_command(ts, seq[i].cmd);
		if (ret)
			return ret;
		if (seq[i].delay_ms)
			msleep(seq[i].delay_ms);
	}
	return 0;
}

/*
 * buf[3]: number of key records (high nibble) and touch points (low nibble).
 * The records follow from buf[4], keys first. Returns the number of records read.
 */
static int cst3530_read_report(struct cst3530_ts *ts, u8 *buf)
{
	__be32 reg = cpu_to_be32(CST3530_REG_REPORT);
	struct i2c_msg msgs[2] = {
		{
			.addr = ts->client->addr,
			.len = sizeof(reg),
			.buf = (u8 *)&reg,
		},
		{
			.addr = ts->client->addr,
			.flags = I2C_M_RD,
			.len = CST3530_HEAD_LEN,
			.buf = buf,
		},
	};
	int records, len, ret;

	ret = i2c_transfer(ts->client->adapter, msgs, 2);
	if (ret != 2)
		return ret < 0 ? ret : -EIO;
	if (buf[3] == 0xff)
		return -ENODATA;	/* not initialized, or it was reset */

	records = (buf[3] >> 4) + (buf[3] & 0x0f);
	records = min(records, (CST3530_REPORT_MAX - 4) / CST3530_POINT_LEN);
	if (records > 1) {
		len = (records - 1) * CST3530_POINT_LEN;
		ret = i2c_master_recv(ts->client, buf + CST3530_HEAD_LEN, len);
		if (ret != len)
			records = ret < 0 ? ret : -EIO;
	}
	/* The chip waits for this before it writes the next report. */
	ret = cst3530_command(ts, CST3530_CMD_REPORT_DONE);

	return ret ? ret : records;
}

static void cst3530_poll(struct input_dev *input)
{
	struct cst3530_ts *ts = input_get_drvdata(input);
	u8 buf[CST3530_REPORT_MAX];
	int records, i;

	records = cst3530_read_report(ts, buf);
	if (records < 0) {
		if (records == -ENODATA &&
		    ++ts->bad_reports % CST3530_REINIT_REPORTS == 0)
			cst3530_init_chip(ts);
		return;
	}
	ts->bad_reports = 0;

	for (i = buf[3] >> 4; i < records; i++) {
		const u8 *pt = &buf[4 + i * CST3530_POINT_LEN];
		int slot;

		/* pt[4]: contact ID (low nibble), 0 in the high nibble = lifted */
		if (!(pt[4] >> 4))
			continue;
		slot = input_mt_get_slot_by_key(input, pt[4] & 0x0f);
		if (slot < 0)
			continue;
		input_mt_slot(input, slot);
		input_mt_report_slot_state(input, MT_TOOL_FINGER, true);
		touchscreen_report_pos(input, &ts->prop,
				       pt[0] | (pt[3] & 0x0f) << 8,
				       pt[1] | (pt[3] & 0xf0) << 4, true);
	}

	/* Contacts that were not reported are released here (DROP_UNUSED). */
	input_mt_sync_frame(input);
	input_sync(input);
}

static irqreturn_t cst3530_irq_handler(int irq, void *dev_id)
{
	struct cst3530_ts *ts = dev_id;

	cst3530_poll(ts->input);
	return IRQ_HANDLED;
}

static int cst3530_probe(struct i2c_client *client)
{
	struct cst3530_ts *ts;
	int ret;

	ts = devm_kzalloc(&client->dev, sizeof(*ts), GFP_KERNEL);
	if (!ts)
		return -ENOMEM;

	ts->client = client;
	i2c_set_clientdata(client, ts);
	ts->reset_gpio = devm_gpiod_get_optional(&client->dev, "reset",
						 GPIOD_OUT_HIGH);
	if (IS_ERR(ts->reset_gpio))
		return dev_err_probe(&client->dev, PTR_ERR(ts->reset_gpio),
				     "failed to get reset gpio\n");

	if (ts->reset_gpio) {
		gpiod_set_value_cansleep(ts->reset_gpio, 1);
		msleep(10);
		gpiod_set_value_cansleep(ts->reset_gpio, 0);
		msleep(50);
	}

	ret = cst3530_init_chip(ts);
	if (ret)
		return dev_err_probe(&client->dev, ret, "no response\n");

	ts->input = devm_input_allocate_device(&client->dev);
	if (!ts->input)
		return -ENOMEM;

	ts->input->name = "Hynitron CST3530 Touchscreen";
	ts->input->id.bustype = BUS_I2C;
	input_set_drvdata(ts->input, ts);

	input_set_abs_params(ts->input, ABS_MT_POSITION_X, 0, 479, 0, 0);
	input_set_abs_params(ts->input, ABS_MT_POSITION_Y, 0, 479, 0, 0);
	touchscreen_parse_properties(ts->input, true, &ts->prop);

	ret = input_mt_init_slots(ts->input, CST3530_MAX_POINTS,
				  INPUT_MT_DIRECT | INPUT_MT_DROP_UNUSED);
	if (ret)
		return ret;

	if (client->irq > 0) {
		ret = devm_request_threaded_irq(&client->dev, client->irq,
						NULL, cst3530_irq_handler,
						IRQF_TRIGGER_FALLING | IRQF_ONESHOT,
						"cst3530", ts);
		if (ret)
			return ret;
	} else {
		ret = input_setup_polling(ts->input, cst3530_poll);
		if (ret)
			return ret;
		input_set_poll_interval(ts->input, CST3530_POLL_MS);
	}

	return input_register_device(ts->input);
}

static int __maybe_unused cst3530_suspend(struct device *dev)
{
	struct cst3530_ts *ts = dev_get_drvdata(dev);

	/*
	 * Input polling is frozen by system_freezable_wq. Acknowledge any
	 * pending report so the active-low touch INT line (LPG1/GPIO1)
	 * returns HIGH before entering Light Sleep.
	 */
	if (ts)
		cst3530_command(ts, CST3530_CMD_REPORT_DONE);
	return 0;
}

static int __maybe_unused cst3530_resume(struct device *dev)
{
	struct cst3530_ts *ts = dev_get_drvdata(dev);

	/* Drain the wake-inducing report so tapping to wake does not click. */
	if (ts)
		cst3530_command(ts, CST3530_CMD_REPORT_DONE);
	return 0;
}

static SIMPLE_DEV_PM_OPS(cst3530_pm_ops, cst3530_suspend, cst3530_resume);

static const struct of_device_id cst3530_of_match[] = {
	{ .compatible = "hynitron,cst3530" },
	{ }
};
MODULE_DEVICE_TABLE(of, cst3530_of_match);

static const struct i2c_device_id cst3530_id[] = {
	{ "cst3530" },
	{ }
};
MODULE_DEVICE_TABLE(i2c, cst3530_id);

static struct i2c_driver cst3530_driver = {
	.driver = {
		.name = "cst3530",
		.of_match_table = cst3530_of_match,
		.pm = &cst3530_pm_ops,
	},
	.probe = cst3530_probe,
	.id_table = cst3530_id,
};
module_i2c_driver(cst3530_driver);

MODULE_AUTHOR("CoreP4X Linux Team");
MODULE_DESCRIPTION("Hynitron CST3530 I2C multitouch driver for M5Stack CoreP4X");
MODULE_LICENSE("GPL");
