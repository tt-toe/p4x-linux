// SPDX-License-Identifier: GPL-2.0-only
/*
 * Everest ES7210 four-channel audio ADC - M5Stack CoreP4X capture front end.
 *
 * CoreP4X wiring (CoreP4X_SCH_20261112):
 *   MIC1 = on-board MEMS microphone (U8 MSM381A3729), MIC2 = MIC2_P/N,
 *   MIC3 = speaker DAC loopback (AEC), MIC4 = unused.
 *   SDOUT1 -> GPIO5 (I2S0 data in), MCLK/SCLK/LRCK shared with ES8311.
 *
 * ES8311 is the bit/frame clock master of the card's single dai-link and
 * the ESP32-P4 supplies MCLK (256fs), so the ES7210 runs as an I2S slave
 * that needs no per-stream register work. It is bound to the card as an
 * aux device: the vendor (esp-adf) slave init is applied at probe and on
 * resume, and the MIC1/MIC2 PGA gains are exposed as mixer controls.
 * SDOUT1 carries MIC1 (left) / MIC2 (right) as 16-bit I2S, which is also
 * read correctly from a 32-bit slot.
 *
 * Ported from m5stack-tab5-linux 0134-tab5-es7210-codec.patch (Linux 7.2)
 * to Linux 6.18: one-argument i2c probe, devm regulator supply ordering.
 */
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/regmap.h>
#include <linux/regulator/consumer.h>
#include <sound/soc.h>
#include <sound/tlv.h>

#define ES7210_RESET		0x00
#define ES7210_MIC1_GAIN	0x43
#define ES7210_MIC2_GAIN	0x44
#define ES7210_MIC3_GAIN	0x45
#define ES7210_MIC4_GAIN	0x46
#define ES7210_MAX_REG		0x4c

struct es7210_priv {
	struct regmap *regmap;
	unsigned int mic_gain[2];
};

static const struct regmap_config es7210_regmap_config = {
	.reg_bits	= 8,
	.val_bits	= 8,
	.max_register	= ES7210_MAX_REG,
	.cache_type	= REGCACHE_NONE,
};

/*
 * esp-adf es7210.c: es7210_open() + mic_select(MIC1|MIC2) + es7210_start(),
 * slave mode, I2S 16-bit, ~30 dB PGA. MIC1/MIC2 gains are written last
 * from es7210_priv so a resume keeps the user's mixer settings.
 */
static const struct reg_sequence es7210_init[] = {
	{ 0x00, 0xff },		/* reset */
	{ 0x00, 0x41 },
	{ 0x01, 0x3f },		/* all clocks off */
	{ 0x09, 0x30 },		/* state-machine timing */
	{ 0x0a, 0x30 },
	{ 0x23, 0x2a },		/* ADC12 HPF */
	{ 0x22, 0x0a },
	{ 0x20, 0x0a },		/* ADC34 HPF */
	{ 0x21, 0x2a },
	{ 0x08, 0x10 },		/* slave mode; keep post-reset bit4 */
	{ 0x40, 0x43 },		/* analog on, VDDA 3.3 V, VMID 5k */
	{ 0x41, 0x70 },		/* MIC12 bias ~2.87 V */
	{ 0x42, 0x70 },		/* MIC34 bias ~2.87 V */
	{ 0x07, 0x20 },		/* OSR */
	{ 0x02, 0xc1 },		/* main clock: clear state, MCLK/1 */
	{ 0x43, 0x00 }, { 0x44, 0x00 }, { 0x45, 0x00 }, { 0x46, 0x00 },
	{ 0x4b, 0xff },		/* MIC12 pair power down */
	{ 0x4c, 0xff },		/* MIC34 pair power down */
	{ 0x01, 0x34 },		/* ADC12 clocks run */
	{ 0x4b, 0x00 },		/* MIC12 pair on (MIC34 stay off) */
	{ 0x12, 0x00 },		/* stereo I2S, no TDM */
	{ 0x06, 0x00 },		/* power-down release */
	{ 0x40, 0x43 },
	{ 0x47, 0x08 },		/* MIC1 LP PGA power */
	{ 0x48, 0x08 },		/* MIC2 */
	{ 0x49, 0x08 },		/* MIC3 */
	{ 0x4a, 0x08 },		/* MIC4 */
	{ 0x00, 0x71 },		/* vendor tail reset */
	{ 0x00, 0x41 },
	{ 0x14, 0x00 },		/* ADC12 unmute */
	{ 0x15, 0x00 },		/* ADC34 unmute */
	{ 0x11, 0x60 },		/* SDP: I2S, 16-bit */
};

#define ES7210_PGA_ON		0x10
#define ES7210_PGA_MAX		14	/* 0..10: 3 dB steps, 11: 33 dB, 12..14: 34.5..37.5 dB */
#define ES7210_PGA_DEFAULT	10	/* 30 dB (esp-adf default) */

static int es7210_apply(struct es7210_priv *priv)
{
	int ret;

	ret = regmap_multi_reg_write(priv->regmap, es7210_init,
				     ARRAY_SIZE(es7210_init));
	if (ret)
		return ret;
	ret = regmap_write(priv->regmap, ES7210_MIC1_GAIN,
			   ES7210_PGA_ON | priv->mic_gain[0]);
	if (ret)
		return ret;
	return regmap_write(priv->regmap, ES7210_MIC2_GAIN,
			    ES7210_PGA_ON | priv->mic_gain[1]);
}

static const DECLARE_TLV_DB_RANGE(es7210_pga_tlv,
	0, 10, TLV_DB_SCALE_ITEM(0, 300, 0),
	11, 11, TLV_DB_SCALE_ITEM(3300, 0, 0),
	12, 14, TLV_DB_SCALE_ITEM(3450, 150, 0),
);

static int es7210_gain_get(struct snd_kcontrol *kc,
			   struct snd_ctl_elem_value *uc)
{
	struct snd_soc_component *c = snd_kcontrol_chip(kc);
	struct es7210_priv *priv = snd_soc_component_get_drvdata(c);
	struct soc_mixer_control *mc = (void *)kc->private_value;

	uc->value.integer.value[0] = priv->mic_gain[mc->reg == ES7210_MIC2_GAIN];
	return 0;
}

static int es7210_gain_put(struct snd_kcontrol *kc,
			   struct snd_ctl_elem_value *uc)
{
	struct snd_soc_component *c = snd_kcontrol_chip(kc);
	struct es7210_priv *priv = snd_soc_component_get_drvdata(c);
	struct soc_mixer_control *mc = (void *)kc->private_value;
	unsigned int idx = mc->reg == ES7210_MIC2_GAIN;
	long val = uc->value.integer.value[0];
	int ret;

	if (val < 0 || val > ES7210_PGA_MAX)
		return -EINVAL;
	if (priv->mic_gain[idx] == val)
		return 0;
	ret = regmap_write(priv->regmap, mc->reg, ES7210_PGA_ON | val);
	if (ret)
		return ret;
	priv->mic_gain[idx] = val;
	return 1;
}

static const struct snd_kcontrol_new es7210_controls[] = {
	SOC_SINGLE_EXT_TLV("MIC1 Capture Volume", ES7210_MIC1_GAIN, 0,
			   ES7210_PGA_MAX, 0, es7210_gain_get, es7210_gain_put,
			   es7210_pga_tlv),
	SOC_SINGLE_EXT_TLV("MIC2 Capture Volume", ES7210_MIC2_GAIN, 0,
			   ES7210_PGA_MAX, 0, es7210_gain_get, es7210_gain_put,
			   es7210_pga_tlv),
};

static int es7210_component_resume(struct snd_soc_component *c)
{
	return es7210_apply(snd_soc_component_get_drvdata(c));
}

static const struct snd_soc_component_driver es7210_component = {
	.controls		= es7210_controls,
	.num_controls		= ARRAY_SIZE(es7210_controls),
	.resume			= es7210_component_resume,
	.idle_bias_on		= 1,
	.endianness		= 1,
};

static int es7210_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct es7210_priv *priv;
	int ret;

	priv = devm_kzalloc(dev, sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;
	priv->mic_gain[0] = ES7210_PGA_DEFAULT;
	priv->mic_gain[1] = ES7210_PGA_DEFAULT;

	/* AVDD is the M5IOE1-switched audio rail: defer until it is up. */
	ret = devm_regulator_get_enable(dev, "AVDD");
	if (ret)
		return dev_err_probe(dev, ret, "AVDD supply\n");

	priv->regmap = devm_regmap_init_i2c(client, &es7210_regmap_config);
	if (IS_ERR(priv->regmap))
		return PTR_ERR(priv->regmap);
	i2c_set_clientdata(client, priv);

	ret = es7210_apply(priv);
	if (ret)
		return dev_err_probe(dev, ret, "init sequence\n");

	ret = devm_snd_soc_register_component(dev, &es7210_component, NULL, 0);
	if (ret)
		return ret;

	dev_info(dev, "ES7210 ADC ready (MIC1/MIC2 on SDOUT1, slave)\n");
	return 0;
}

static const struct of_device_id es7210_of_match[] = {
	{ .compatible = "everest,es7210" },
	{ }
};
MODULE_DEVICE_TABLE(of, es7210_of_match);

static const struct i2c_device_id es7210_i2c_id[] = {
	{ "es7210" },
	{ }
};
MODULE_DEVICE_TABLE(i2c, es7210_i2c_id);

static struct i2c_driver es7210_driver = {
	.driver = {
		.name		= "es7210",
		.of_match_table	= es7210_of_match,
	},
	.probe		= es7210_probe,
	.id_table	= es7210_i2c_id,
};
module_i2c_driver(es7210_driver);

MODULE_DESCRIPTION("Everest ES7210 ADC (M5Stack CoreP4X capture)");
MODULE_LICENSE("GPL");
