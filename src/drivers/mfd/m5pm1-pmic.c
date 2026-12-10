// SPDX-License-Identifier: GPL-2.0-only
/*
 * M5Stack M5PM1 PMIC driver for CoreP4X (I2C 0x6e, 100 kHz standard mode).
 *
 * Provides safe system power-off and restart via SYS_CMD (0x0c) and exposes
 * battery / VIN / 5VINOUT voltage telemetry via sysfs.
 */

#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/reboot.h>

#define M5PM1_REG_DEVICE_ID	0x00
#define M5PM1_REG_DEVICE_MODEL	0x01
#define M5PM1_REG_HW_REV	0x02
#define M5PM1_REG_SW_REV	0x03
#define M5PM1_REG_PWR_SRC	0x04
#define M5PM1_REG_SYS_CMD	0x0c

#define M5PM1_REG_VBAT_L	0x22
#define M5PM1_REG_VBAT_H	0x23
#define M5PM1_REG_VIN_L		0x24
#define M5PM1_REG_VIN_H		0x25
#define M5PM1_REG_5VINOUT_L	0x26
#define M5PM1_REG_5VINOUT_H	0x27

#define M5PM1_SYS_CMD_SHUTDOWN	0xa1
#define M5PM1_SYS_CMD_REBOOT	0xa2

struct m5pm1 {
	struct i2c_client *client;
};

static int m5pm1_read_mv12(struct i2c_client *client, u8 reg_lo, u8 reg_hi)
{
	int lo = i2c_smbus_read_byte_data(client, reg_lo);
	int hi;

	if (lo < 0)
		return lo;
	hi = i2c_smbus_read_byte_data(client, reg_hi);
	if (hi < 0)
		return hi;

	return ((hi & 0x0f) << 8) | (lo & 0xff);
}

static ssize_t vbat_mv_show(struct device *dev, struct device_attribute *attr,
			    char *buf)
{
	int mv = m5pm1_read_mv12(to_i2c_client(dev), M5PM1_REG_VBAT_L,
				 M5PM1_REG_VBAT_H);

	if (mv < 0)
		return mv;
	return sysfs_emit(buf, "%d\n", mv);
}
static DEVICE_ATTR_RO(vbat_mv);

static ssize_t vin_mv_show(struct device *dev, struct device_attribute *attr,
			   char *buf)
{
	int mv = m5pm1_read_mv12(to_i2c_client(dev), M5PM1_REG_VIN_L,
				 M5PM1_REG_VIN_H);

	if (mv < 0)
		return mv;
	return sysfs_emit(buf, "%d\n", mv);
}
static DEVICE_ATTR_RO(vin_mv);

static ssize_t v5inout_mv_show(struct device *dev,
			       struct device_attribute *attr, char *buf)
{
	int mv = m5pm1_read_mv12(to_i2c_client(dev), M5PM1_REG_5VINOUT_L,
				 M5PM1_REG_5VINOUT_H);

	if (mv < 0)
		return mv;
	return sysfs_emit(buf, "%d\n", mv);
}
static DEVICE_ATTR_RO(v5inout_mv);

static ssize_t pwr_src_show(struct device *dev, struct device_attribute *attr,
			    char *buf)
{
	int src = i2c_smbus_read_byte_data(to_i2c_client(dev), M5PM1_REG_PWR_SRC);

	if (src < 0)
		return src;
	return sysfs_emit(buf, "%d\n", src & 0x07);
}
static DEVICE_ATTR_RO(pwr_src);

static struct attribute *m5pm1_attrs[] = {
	&dev_attr_vbat_mv.attr,
	&dev_attr_vin_mv.attr,
	&dev_attr_v5inout_mv.attr,
	&dev_attr_pwr_src.attr,
	NULL,
};
ATTRIBUTE_GROUPS(m5pm1);

static int m5pm1_power_off(struct sys_off_data *data)
{
	struct m5pm1 *pm = data->cb_data;

	dev_info(&pm->client->dev, "requesting M5PM1 shutdown\n");
	i2c_smbus_write_byte_data(pm->client, M5PM1_REG_SYS_CMD,
				  M5PM1_SYS_CMD_SHUTDOWN);
	return NOTIFY_DONE;
}

static int m5pm1_restart(struct sys_off_data *data)
{
	struct m5pm1 *pm = data->cb_data;

	dev_info(&pm->client->dev, "requesting M5PM1 reboot\n");
	i2c_smbus_write_byte_data(pm->client, M5PM1_REG_SYS_CMD,
				  M5PM1_SYS_CMD_REBOOT);
	return NOTIFY_DONE;
}

static int m5pm1_probe(struct i2c_client *client)
{
	struct m5pm1 *pm;
	int id, model, sw;
	int ret;

	pm = devm_kzalloc(&client->dev, sizeof(*pm), GFP_KERNEL);
	if (!pm)
		return -ENOMEM;

	pm->client = client;
	i2c_set_clientdata(client, pm);

	id = i2c_smbus_read_byte_data(client, M5PM1_REG_DEVICE_ID);
	model = i2c_smbus_read_byte_data(client, M5PM1_REG_DEVICE_MODEL);
	sw = i2c_smbus_read_byte_data(client, M5PM1_REG_SW_REV);
	if (id < 0 || model < 0 || sw < 0)
		return dev_err_probe(&client->dev,
				     id < 0 ? id : (model < 0 ? model : sw),
				     "failed to probe M5PM1\n");

	if (device_property_read_bool(&client->dev, "system-power-controller")) {
		ret = devm_register_sys_off_handler(&client->dev,
						    SYS_OFF_MODE_POWER_OFF,
						    SYS_OFF_PRIO_DEFAULT,
						    m5pm1_power_off, pm);
		if (ret)
			return ret;

		ret = devm_register_sys_off_handler(&client->dev,
						    SYS_OFF_MODE_RESTART,
						    SYS_OFF_PRIO_LOW,
						    m5pm1_restart, pm);
		if (ret)
			return ret;
	}

	dev_info(&client->dev, "M5PM1 probed (id=0x%02x model=0x%02x sw=0x%02x)\n",
		 id, model, sw);
	return 0;
}

static const struct of_device_id m5pm1_of_match[] = {
	{ .compatible = "m5stack,m5pm1" },
	{ }
};
MODULE_DEVICE_TABLE(of, m5pm1_of_match);

static const struct i2c_device_id m5pm1_id[] = {
	{ "m5pm1" },
	{ }
};
MODULE_DEVICE_TABLE(i2c, m5pm1_id);

static struct i2c_driver m5pm1_driver = {
	.driver = {
		.name = "m5pm1-pmic",
		.of_match_table = m5pm1_of_match,
		.dev_groups = m5pm1_groups,
	},
	.probe = m5pm1_probe,
	.id_table = m5pm1_id,
};
module_i2c_driver(m5pm1_driver);

MODULE_AUTHOR("CoreP4X Linux Team");
MODULE_DESCRIPTION("M5Stack M5PM1 PMIC and system power-off driver");
MODULE_LICENSE("GPL");
