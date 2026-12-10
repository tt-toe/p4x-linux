// SPDX-License-Identifier: GPL-2.0-only
/*
 * ESP32-P4 fast direct-MMIO GPIO bit-bang SPI host for microSD (CoreP4X).
 *
 * Adapted from m5stack-tab5-linux 0128-spi-esp32p4-fastbb.patch to Linux 6.18
 * MMU: maps the shared GPIO block with devm_ioremap() (owned by pinctrl)
 * and devm_spi_alloc_host().
 */

#include <linux/bits.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/spi/spi.h>
#include <linux/gpio/consumer.h>

/* ESP32-P4 GPIO register offsets relative to 0x500e0000 */
#define ESP32P4_GPIO_OUT_W1TS_REG	0x0008
#define ESP32P4_GPIO_OUT_W1TC_REG	0x000c
#define ESP32P4_GPIO_OUT1_W1TS_REG	0x0014
#define ESP32P4_GPIO_OUT1_W1TC_REG	0x0018
#define ESP32P4_GPIO_ENABLE_W1TS_REG	0x0024
#define ESP32P4_GPIO_ENABLE1_W1TS_REG	0x0030
#define ESP32P4_GPIO_IN_REG		0x003c
#define ESP32P4_GPIO_IN1_REG		0x0040

struct esp32p4_fastbb {
	void __iomem *gpio_base;
	u32 sck_pin;
	u32 mosi_pin;
	u32 miso_pin;
	u32 cs_pin;
};

static inline void fastbb_set(struct esp32p4_fastbb *bb, u32 pin, bool high)
{
	u32 reg;
	u32 mask = BIT(pin & 31);

	if (pin < 32)
		reg = high ? ESP32P4_GPIO_OUT_W1TS_REG : ESP32P4_GPIO_OUT_W1TC_REG;
	else
		reg = high ? ESP32P4_GPIO_OUT1_W1TS_REG : ESP32P4_GPIO_OUT1_W1TC_REG;
	writel_relaxed(mask, bb->gpio_base + reg);
}

static inline bool fastbb_get(struct esp32p4_fastbb *bb, u32 pin)
{
	u32 reg = (pin < 32) ? ESP32P4_GPIO_IN_REG : ESP32P4_GPIO_IN1_REG;

	return !!(readl_relaxed(bb->gpio_base + reg) & BIT(pin & 31));
}

static inline void fastbb_enable_out(struct esp32p4_fastbb *bb, u32 pin)
{
	u32 reg = (pin < 32) ? ESP32P4_GPIO_ENABLE_W1TS_REG
			     : ESP32P4_GPIO_ENABLE1_W1TS_REG;

	writel_relaxed(BIT(pin & 31), bb->gpio_base + reg);
}

static u8 fastbb_txrx_byte(struct esp32p4_fastbb *bb, u8 tx)
{
	u8 rx = 0;
	int bit;

	for (bit = 7; bit >= 0; bit--) {
		fastbb_set(bb, bb->mosi_pin, !!(tx & BIT(bit)));
		fastbb_set(bb, bb->sck_pin, true);
		rx = (rx << 1) | (fastbb_get(bb, bb->miso_pin) ? 1 : 0);
		fastbb_set(bb, bb->sck_pin, false);
	}
	return rx;
}

static void fastbb_set_cs(struct spi_device *spi, bool enable)
{
	struct esp32p4_fastbb *bb = spi_controller_get_devdata(spi->controller);
	bool high = enable;

	if (spi->mode & SPI_CS_HIGH)
		high = !high;
	fastbb_set(bb, bb->cs_pin, high);
}

static int fastbb_transfer_one(struct spi_controller *host,
			       struct spi_device *spi,
			       struct spi_transfer *xfer)
{
	struct esp32p4_fastbb *bb = spi_controller_get_devdata(host);
	const u8 *tx = xfer->tx_buf;
	u8 *rx = xfer->rx_buf;
	unsigned int i;

	(void)spi;
	for (i = 0; i < xfer->len; i++) {
		u8 out = tx ? tx[i] : 0xff;
		u8 in = fastbb_txrx_byte(bb, out);

		if (rx)
			rx[i] = in;
	}
	return 0;
}

static int esp32p4_fastbb_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct spi_controller *host;
	struct esp32p4_fastbb *bb;
	struct resource *res;
	unsigned int i;
	int ret;
	static const struct {
		const char *con;
		enum gpiod_flags flags;
	} pins[] = {
		{ "fastbb-sck", GPIOD_OUT_LOW },
		{ "fastbb-mosi", GPIOD_OUT_HIGH },
		{ "fastbb-miso", GPIOD_IN },
		{ "fastbb-cs", GPIOD_OUT_HIGH },
	};

	host = devm_spi_alloc_host(dev, sizeof(*bb));
	if (!host)
		return -ENOMEM;

	bb = spi_controller_get_devdata(host);
	/*
	 * The GPIO block is owned by the pinctrl/GPIO driver; only map it
	 * (no request_mem_region) for the W1TS/W1TC/IN fast path.
	 */
	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!res)
		return -EINVAL;
	bb->gpio_base = devm_ioremap(dev, res->start, resource_size(res));
	if (!bb->gpio_base)
		return -ENOMEM;

	/*
	 * Claim the pads through gpiolib so the pinctrl driver selects the
	 * GPIO function, matrix output and input enable (MISO) for them.
	 */
	for (i = 0; i < ARRAY_SIZE(pins); i++) {
		struct gpio_desc *d = devm_gpiod_get_optional(dev, pins[i].con,
							      pins[i].flags);

		if (IS_ERR(d))
			return dev_err_probe(dev, PTR_ERR(d), "cannot get %s gpio\n",
					     pins[i].con);
	}

	ret = device_property_read_u32(dev, "espressif,sck-pin", &bb->sck_pin);
	ret |= device_property_read_u32(dev, "espressif,mosi-pin", &bb->mosi_pin);
	ret |= device_property_read_u32(dev, "espressif,miso-pin", &bb->miso_pin);
	ret |= device_property_read_u32(dev, "espressif,cs-pin", &bb->cs_pin);
	if (ret)
		return dev_err_probe(dev, -EINVAL, "missing fastbb pin properties\n");

	fastbb_set(bb, bb->sck_pin, false);
	fastbb_set(bb, bb->mosi_pin, true);
	fastbb_set(bb, bb->cs_pin, true);
	fastbb_enable_out(bb, bb->sck_pin);
	fastbb_enable_out(bb, bb->mosi_pin);
	fastbb_enable_out(bb, bb->cs_pin);

	host->dev.of_node = dev->of_node;
	host->mode_bits = SPI_CPOL | SPI_CPHA | SPI_CS_HIGH;
	host->bits_per_word_mask = SPI_BPW_MASK(8);
	host->num_chipselect = 1;
	host->set_cs = fastbb_set_cs;
	host->transfer_one = fastbb_transfer_one;

	return devm_spi_register_controller(dev, host);
}

static const struct of_device_id esp32p4_fastbb_of_match[] = {
	{ .compatible = "espressif,esp32p4-fastbb-spi" },
	{ }
};
MODULE_DEVICE_TABLE(of, esp32p4_fastbb_of_match);

static struct platform_driver esp32p4_fastbb_driver = {
	.driver = {
		.name = "spi-esp32p4-fastbb",
		.of_match_table = esp32p4_fastbb_of_match,
	},
	.probe = esp32p4_fastbb_probe,
};
module_platform_driver(esp32p4_fastbb_driver);

MODULE_AUTHOR("CoreP4X Linux Team");
MODULE_DESCRIPTION("ESP32-P4 fast MMIO bit-bang SPI host for microSD");
MODULE_LICENSE("GPL");
