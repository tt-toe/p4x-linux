// SPDX-License-Identifier: GPL-2.0-only
/*
 * Hynitron CST3530 capacitive multitouch driver for M5Stack CoreP4X.
 *
 * I2C address 0x58 on Internal I2C0, 480x480 resolution, up to 5 points.
 * Reset controlled by M5IOE1 PYG8; supports threaded IRQ or polling fallback.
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
#define CST3530_REG_REPORT	0xd000
#define CST3530_REPORT_LEN	28
#define CST3530_POLL_MS		20

struct cst3530_ts {
	struct i2c_client *client;
	struct input_dev *input;
	struct touchscreen_properties prop;
	struct gpio_desc *reset_gpio;
};

static int cst3530_read_report(struct cst3530_ts *ts, u8 *buf, size_t len)
{
	u8 reg[2] = { CST3530_REG_REPORT >> 8, CST3530_REG_REPORT & 0xff };
	struct i2c_msg msgs[2] = {
		{
			.addr = ts->client->addr,
			.flags = 0,
			.len = sizeof(reg),
			.buf = reg,
		},
		{
			.addr = ts->client->addr,
			.flags = I2C_M_RD,
			.len = len,
			.buf = buf,
		},
	};
	int ret = i2c_transfer(ts->client->adapter, msgs, 2);

	return (ret == 2) ? 0 : (ret < 0 ? ret : -EIO);
}

static void cst3530_poll(struct input_dev *input)
{
	struct cst3530_ts *ts = input_get_drvdata(input);
	u8 buf[CST3530_REPORT_LEN];
	int count, i;

	if (cst3530_read_report(ts, buf, sizeof(buf)))
		return;

	count = buf[5] & 0x0f;
	if (count > CST3530_MAX_POINTS)
		count = CST3530_MAX_POINTS;

	for (i = 0; i < CST3530_MAX_POINTS; i++) {
		bool active = false;
		u16 x = 0, y = 0;

		if (i < count) {
			const u8 *pt = &buf[i * 5];
			u8 status = pt[0] & 0x0f;

			if (status == 0x06) {
				x = ((u16)pt[1] << 4) | ((pt[3] >> 4) & 0x0f);
				y = ((u16)pt[2] << 4) | (pt[3] & 0x0f);
				active = true;
			}
		}

		input_mt_slot(input, i);
		input_mt_report_slot_state(input, MT_TOOL_FINGER, active);
		if (active)
			touchscreen_report_pos(input, &ts->prop, x, y, true);
	}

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
	},
	.probe = cst3530_probe,
	.id_table = cst3530_id,
};
module_i2c_driver(cst3530_driver);

MODULE_AUTHOR("CoreP4X Linux Team");
MODULE_DESCRIPTION("Hynitron CST3530 I2C multitouch driver for M5Stack CoreP4X");
MODULE_LICENSE("GPL");
