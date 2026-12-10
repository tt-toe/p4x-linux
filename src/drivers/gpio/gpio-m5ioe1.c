// SPDX-License-Identifier: GPL-2.0-only
/*
 * M5Stack M5IOE1 (PY32L020) I2C GPIO (14-line) and PWM (4-channel) expander.
 *
 * Adapted for M5Stack CoreP4X on Linux 6.18 MMU. Follows the non-destructive
 * probe convention of m5stack-tab5-linux's PI4IOE5V6408 driver: probe reads
 * existing hardware state without clobbering output latches.
 */

#include <linux/bits.h>
#include <linux/gpio/driver.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/pwm.h>

#define M5IOE1_NGPIO		14
#define M5IOE1_NPWM		4

#define M5IOE1_REG_UID_L	0x00
#define M5IOE1_REG_UID_H	0x01
#define M5IOE1_REG_REV		0x02

#define M5IOE1_REG_GPIO_MODE_L	0x03
#define M5IOE1_REG_GPIO_MODE_H	0x04
#define M5IOE1_REG_GPIO_OUT_L	0x05
#define M5IOE1_REG_GPIO_OUT_H	0x06
#define M5IOE1_REG_GPIO_IN_L	0x07
#define M5IOE1_REG_GPIO_IN_H	0x08
#define M5IOE1_REG_GPIO_PU_L	0x09
#define M5IOE1_REG_GPIO_PU_H	0x0a
#define M5IOE1_REG_GPIO_PD_L	0x0b
#define M5IOE1_REG_GPIO_PD_H	0x0c
#define M5IOE1_REG_GPIO_DRV_L	0x13
#define M5IOE1_REG_GPIO_DRV_H	0x14

#define M5IOE1_REG_PWM_BASE	0x1b
#define M5IOE1_REG_PWM_FREQ_L	0x25
#define M5IOE1_REG_PWM_FREQ_H	0x26
#define M5IOE1_REG_I2C_CFG	0x23

#define M5IOE1_PWM_EN		BIT(7)
#define M5IOE1_PWM_POL		BIT(6)
#define M5IOE1_PWM_DUTY_MAX	0x0fffu

/* GPIO line driven by each PWM channel (M5IOE1.cpp setPwmDuty12bit). */
static const u8 m5ioe1_pwm_pin[M5IOE1_NPWM] = { 8, 7, 10, 9 };

struct m5ioe1 {
	struct i2c_client *client;
	struct gpio_chip gc;
	struct mutex lock;
};

static int m5ioe1_reg_read(struct m5ioe1 *ioe, u8 reg)
{
	return i2c_smbus_read_byte_data(ioe->client, reg);
}

static int m5ioe1_reg_write(struct m5ioe1 *ioe, u8 reg, u8 val)
{
	return i2c_smbus_write_byte_data(ioe->client, reg, val);
}

static int m5ioe1_update_bit(struct m5ioe1 *ioe, u8 reg_lo, u8 reg_hi,
			     unsigned int offset, bool set)
{
	u8 reg = (offset < 8) ? reg_lo : reg_hi;
	u8 mask = BIT(offset & 7);
	int cur;
	u8 next;

	cur = m5ioe1_reg_read(ioe, reg);
	if (cur < 0)
		return cur;

	next = set ? (cur | mask) : (cur & ~mask);
	if (next == cur)
		return 0;

	return m5ioe1_reg_write(ioe, reg, next);
}

static int m5ioe1_get_direction(struct gpio_chip *gc, unsigned int offset)
{
	struct m5ioe1 *ioe = gpiochip_get_data(gc);
	u8 reg = (offset < 8) ? M5IOE1_REG_GPIO_MODE_L : M5IOE1_REG_GPIO_MODE_H;
	int val;

	mutex_lock(&ioe->lock);
	val = m5ioe1_reg_read(ioe, reg);
	mutex_unlock(&ioe->lock);
	if (val < 0)
		return val;

	return (val & BIT(offset & 7)) ? GPIO_LINE_DIRECTION_OUT
				       : GPIO_LINE_DIRECTION_IN;
}

static int m5ioe1_direction_input(struct gpio_chip *gc, unsigned int offset)
{
	struct m5ioe1 *ioe = gpiochip_get_data(gc);
	int ret;

	mutex_lock(&ioe->lock);
	ret = m5ioe1_update_bit(ioe, M5IOE1_REG_GPIO_MODE_L,
				M5IOE1_REG_GPIO_MODE_H, offset, false);
	mutex_unlock(&ioe->lock);
	return ret;
}

static int m5ioe1_direction_output(struct gpio_chip *gc, unsigned int offset,
				   int value)
{
	struct m5ioe1 *ioe = gpiochip_get_data(gc);
	int ret;

	mutex_lock(&ioe->lock);
	/* Configure push-pull drive for digital outputs without external PU. */
	ret = m5ioe1_update_bit(ioe, M5IOE1_REG_GPIO_DRV_L,
				M5IOE1_REG_GPIO_DRV_H, offset, false);
	if (!ret)
		ret = m5ioe1_update_bit(ioe, M5IOE1_REG_GPIO_OUT_L,
					M5IOE1_REG_GPIO_OUT_H, offset, !!value);
	if (!ret)
		ret = m5ioe1_update_bit(ioe, M5IOE1_REG_GPIO_MODE_L,
					M5IOE1_REG_GPIO_MODE_H, offset, true);
	mutex_unlock(&ioe->lock);
	return ret;
}

static int m5ioe1_get(struct gpio_chip *gc, unsigned int offset)
{
	struct m5ioe1 *ioe = gpiochip_get_data(gc);
	u8 reg = (offset < 8) ? M5IOE1_REG_GPIO_IN_L : M5IOE1_REG_GPIO_IN_H;
	int val;

	mutex_lock(&ioe->lock);
	val = m5ioe1_reg_read(ioe, reg);
	mutex_unlock(&ioe->lock);
	if (val < 0)
		return val;

	return !!(val & BIT(offset & 7));
}

static int m5ioe1_set(struct gpio_chip *gc, unsigned int offset, int value)
{
	struct m5ioe1 *ioe = gpiochip_get_data(gc);
	int ret;

	mutex_lock(&ioe->lock);
	ret = m5ioe1_update_bit(ioe, M5IOE1_REG_GPIO_OUT_L,
				M5IOE1_REG_GPIO_OUT_H, offset, !!value);
	mutex_unlock(&ioe->lock);
	return ret;
}

#if IS_ENABLED(CONFIG_PWM)
static int m5ioe1_pwm_apply(struct pwm_chip *chip, struct pwm_device *pwm,
			    const struct pwm_state *state)
{
	struct m5ioe1 *ioe = pwmchip_get_drvdata(chip);
	u8 reg_lo = M5IOE1_REG_PWM_BASE + pwm->hwpwm * 2;
	u8 reg_hi = reg_lo + 1;
	u16 freq_hz = 1000;
	u16 duty = 0;
	u8 hi_val;
	int ret;

	if (state->period > 0) {
		u64 f = div64_u64(NSEC_PER_SEC, state->period);

		if (f < 10)
			f = 10;
		else if (f > 20000)
			f = 20000;
		freq_hz = (u16)f;

		duty = (u16)div64_u64(state->duty_cycle * M5IOE1_PWM_DUTY_MAX,
				      state->period);
		if (duty > M5IOE1_PWM_DUTY_MAX)
			duty = M5IOE1_PWM_DUTY_MAX;
	}

	hi_val = (duty >> 8) & 0x0f;
	if (state->enabled && duty > 0)
		hi_val |= M5IOE1_PWM_EN;
	if (state->polarity == PWM_POLARITY_INVERSED)
		hi_val |= M5IOE1_PWM_POL;

	mutex_lock(&ioe->lock);
	ret = m5ioe1_reg_write(ioe, M5IOE1_REG_PWM_FREQ_L, freq_hz & 0xff);
	if (!ret)
		ret = m5ioe1_reg_write(ioe, M5IOE1_REG_PWM_FREQ_H,
				       (freq_hz >> 8) & 0xff);
	if (!ret)
		ret = m5ioe1_reg_write(ioe, reg_lo, duty & 0xff);
	if (!ret)
		ret = m5ioe1_reg_write(ioe, reg_hi, hi_val);
	/*
	 * The PWM signal only reaches the pin when that line is an output.
	 * Outputs default to open drain and the LCD backlight line has no
	 * pull-up, so also select push-pull (as M5GFX does for CoreP4X).
	 */
	if (!ret && state->enabled) {
		unsigned int pin = m5ioe1_pwm_pin[pwm->hwpwm];

		ret = m5ioe1_update_bit(ioe, M5IOE1_REG_GPIO_DRV_L,
					M5IOE1_REG_GPIO_DRV_H, pin, false);
		if (!ret)
			ret = m5ioe1_update_bit(ioe, M5IOE1_REG_GPIO_MODE_L,
						M5IOE1_REG_GPIO_MODE_H, pin, true);
	}
	mutex_unlock(&ioe->lock);
	return ret;
}

static const struct pwm_ops m5ioe1_pwm_ops = {
	.apply = m5ioe1_pwm_apply,
};
#endif

static int m5ioe1_probe(struct i2c_client *client)
{
	struct m5ioe1 *ioe;
	int uid_l, uid_h, rev;
	int ret;

	ioe = devm_kzalloc(&client->dev, sizeof(*ioe), GFP_KERNEL);
	if (!ioe)
		return -ENOMEM;

	ioe->client = client;
	mutex_init(&ioe->lock);
	i2c_set_clientdata(client, ioe);

	uid_l = m5ioe1_reg_read(ioe, M5IOE1_REG_UID_L);
	uid_h = m5ioe1_reg_read(ioe, M5IOE1_REG_UID_H);
	rev = m5ioe1_reg_read(ioe, M5IOE1_REG_REV);
	if (uid_l < 0 || uid_h < 0 || rev < 0)
		return dev_err_probe(&client->dev,
				     uid_l < 0 ? uid_l : (uid_h < 0 ? uid_h : rev),
				     "failed to identify M5IOE1\n");

	/*
	 * Disable the expander's I2C idle sleep (I2C_CFG[3:0] = 0), as the
	 * M5GFX CoreP4X power-on sequence does; a sleeping PY32 can NAK the
	 * first transfer after an idle period.
	 */
	ret = m5ioe1_reg_write(ioe, M5IOE1_REG_I2C_CFG, 0x00);
	if (ret)
		dev_warn(&client->dev, "failed to disable I2C sleep: %d\n", ret);

	ioe->gc.label = dev_name(&client->dev);
	ioe->gc.parent = &client->dev;
	ioe->gc.owner = THIS_MODULE;
	ioe->gc.base = -1;
	ioe->gc.ngpio = M5IOE1_NGPIO;
	ioe->gc.can_sleep = true;
	ioe->gc.get_direction = m5ioe1_get_direction;
	ioe->gc.direction_input = m5ioe1_direction_input;
	ioe->gc.direction_output = m5ioe1_direction_output;
	ioe->gc.get = m5ioe1_get;
	ioe->gc.set = m5ioe1_set;

	ret = devm_gpiochip_add_data(&client->dev, &ioe->gc, ioe);
	if (ret)
		return ret;

#if IS_ENABLED(CONFIG_PWM)
	if (device_property_present(&client->dev, "#pwm-cells")) {
		struct pwm_chip *chip;

		chip = devm_pwmchip_alloc(&client->dev, M5IOE1_NPWM, 0);
		if (IS_ERR(chip))
			return PTR_ERR(chip);
		pwmchip_set_drvdata(chip, ioe);
		chip->ops = &m5ioe1_pwm_ops;
		ret = devm_pwmchip_add(&client->dev, chip);
		if (ret)
			return ret;
	}
#endif

	dev_info(&client->dev, "M5IOE1 probed (uid=0x%04x rev=0x%02x)\n",
		 (uid_h << 8) | uid_l, rev);
	return 0;
}

static const struct of_device_id m5ioe1_of_match[] = {
	{ .compatible = "m5stack,m5ioe1" },
	{ }
};
MODULE_DEVICE_TABLE(of, m5ioe1_of_match);

static const struct i2c_device_id m5ioe1_id[] = {
	{ "m5ioe1" },
	{ }
};
MODULE_DEVICE_TABLE(i2c, m5ioe1_id);

static struct i2c_driver m5ioe1_driver = {
	.driver = {
		.name = "gpio-m5ioe1",
		.of_match_table = m5ioe1_of_match,
	},
	.probe = m5ioe1_probe,
	.id_table = m5ioe1_id,
};
module_i2c_driver(m5ioe1_driver);

MODULE_AUTHOR("CoreP4X Linux Team");
MODULE_DESCRIPTION("M5Stack M5IOE1 I2C GPIO and PWM expander driver");
MODULE_LICENSE("GPL");
