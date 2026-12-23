// SPDX-License-Identifier: GPL-2.0-only
/*
 * MTD access to the last 4 MiB of the ESP32-P4 boot flash (CoreP4X).
 *
 * The kernel executes in place from this flash, and the flash cannot be read
 * while it erases or programs. Each operation therefore stops both harts with
 * stop_machine() and runs p4_flash_ram() from PSRAM, which is on another bus.
 * Reads use the memory window that the SPL maps at 0x40000000.
 *
 * Everything below P4_FLASH_FIRST (bootloaders, kernel, rootfs) is refused.
 */
#include <linux/bitfield.h>
#include <linux/cacheflush.h>
#include <linux/init.h>
#include <linux/io.h>
#include <linux/ktime.h>
#include <linux/module.h>
#include <linux/mtd/mtd.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/sizes.h>
#include <linux/smp.h>
#include <linux/stop_machine.h>

#define P4_FLASH_WINDOW		0x40000000u
#define P4_FLASH_FIRST		0x00c00000u
#define P4_FLASH_END		0x01000000u
#define P4_FLASH_SECTOR		SZ_4K
#define P4_FLASH_PAGE		256u
/* JFFS2 needs erase blocks of at least 8 KiB. */
#define P4_FLASH_ERASESIZE	SZ_8K

/* SPI1 of the flash MSPI, ESP-IDF soc/esp32p4/register/hw_ver3/spi1_mem_c_reg.h */
#define SPI1_CMD		0x00
#define  SPI1_CMD_ST		GENMASK(7, 0)
#define  SPI1_CMD_PE		BIT(17)
#define  SPI1_CMD_USR		BIT(18)
#define SPI1_ADDR		0x04
#define SPI1_CTRL		0x08
/* FASTRD, FREAD_DUAL/QUAD/DIO/QIO and FCMD_QUAD: all off, one data line */
#define  SPI1_CTRL_MODES	(BIT(8) | BIT(13) | BIT(14) | BIT(20) | BIT(23) | BIT(24))
#define SPI1_CLOCK		0x14
#define  SPI1_CLOCK_DIV4	((3 << 16) | (1 << 8) | 3)	/* 80 MHz / 4 */
#define SPI1_USER		0x18
#define  SPI1_USER_MOSI		BIT(27)
#define  SPI1_USER_MISO		BIT(28)
#define  SPI1_USER_ADDR		BIT(30)
#define  SPI1_USER_COMMAND	BIT(31)
#define SPI1_USER1		0x1c
#define  SPI1_USER1_ADDR24	(23u << 26)
#define SPI1_USER2		0x20
#define  SPI1_USER2_CMD8	(7u << 28)
#define SPI1_MOSI_DLEN		0x24
#define SPI1_MISO_DLEN		0x28
#define SPI1_W0			0x58
#define SPI1_FIFO		64u

#define NOR_PP			0x02
#define NOR_RDSR		0x05
#define NOR_WREN		0x06
#define NOR_SE			0x20
#define NOR_RDID		0x9f
#define NOR_SR_WIP		BIT(0)
#define NOR_SR_WEL		BIT(1)
#define NOR_SR_BP		GENMASK(6, 2)

/* One status read takes at least 0.8 us on the wire: more than 3 s. */
#define P4_FLASH_POLLS		4000000u

struct p4_flash_op {
	void __iomem *regs;
	u32 cmd;
	u32 addr;
	u32 len;
	u32 result;
	int ret;
	int cpu;
	u32 parked;
	u32 done;
	u32 data[P4_FLASH_PAGE / 4];
};

struct p4_flash {
	struct mtd_info mtd;
	void __iomem *window;
	struct mutex lock;	/* p4_op, and reads against erase/program */
};

/* In .data: must be reachable while the flash is not. */
static struct p4_flash_op p4_op = { .cmd = NOR_RDID };

static unsigned int erase_max_us, write_max_us;
module_param(erase_max_us, uint, 0644);
MODULE_PARM_DESC(erase_max_us, "Longest erase in us, including the wait to stop both harts");
module_param(write_max_us, uint, 0644);
MODULE_PARM_DESC(write_max_us, "Longest write in us, including the wait to stop both harts");

int esp32p4_flash_cache_invalidate(u32 start, u32 size);

/*
 * Code from here to p4_flash_ram() must not touch flash: no calls, no string
 * or table constants. check-flash-ram.py fails the image build otherwise.
 */
static __always_inline void p4_spi1_run(void __iomem *r, u32 cmd, u32 user,
					u32 addr, u32 out, u32 in, u32 pe)
{
	writel_relaxed(user | SPI1_USER_COMMAND, r + SPI1_USER);
	writel_relaxed(SPI1_USER1_ADDR24, r + SPI1_USER1);
	writel_relaxed(SPI1_USER2_CMD8 | cmd, r + SPI1_USER2);
	writel_relaxed(addr, r + SPI1_ADDR);
	writel_relaxed(out ? out * 8 - 1 : 0, r + SPI1_MOSI_DLEN);
	writel_relaxed(in ? in * 8 - 1 : 0, r + SPI1_MISO_DLEN);
	/* Not writel(): its mmiowb_set_pending() is a call into flash. */
	RISCV_FENCE(w, o);
	writel_relaxed(SPI1_CMD_USR | pe, r + SPI1_CMD);
	while (readl(r + SPI1_CMD) & (SPI1_CMD_USR | SPI1_CMD_ST))
		;
}

static __always_inline u32 p4_spi1_status(void __iomem *r)
{
	p4_spi1_run(r, NOR_RDSR, SPI1_USER_MISO, 0, 0, 1, 0);
	return readl(r + SPI1_W0) & 0xff;
}

static __always_inline int p4_spi1_modify(void __iomem *r, u32 cmd, u32 addr,
					  const u32 *data, u32 len)
{
	u32 i;

	p4_spi1_run(r, NOR_WREN, 0, 0, 0, 0, 0);
	if (!(p4_spi1_status(r) & NOR_SR_WEL))
		return -EROFS;
	for (i = 0; i < DIV_ROUND_UP(len, 4); i++)
		writel_relaxed(data[i], r + SPI1_W0 + i * 4);
	p4_spi1_run(r, cmd, SPI1_USER_ADDR | (len ? SPI1_USER_MOSI : 0),
		    addr, len, 0, SPI1_CMD_PE);
	for (i = 0; i < P4_FLASH_POLLS; i++)
		if (!(p4_spi1_status(r) & NOR_SR_WIP))
			return 0;
	return -ETIMEDOUT;
}

/* .data..read_mostly: a section that vmlinux.lds.S copies to PSRAM as .data. */
static noinline notrace __no_stack_protector __section(".data..read_mostly")
void p4_flash_ram(struct p4_flash_op *op, bool primary)
{
	void __iomem *r = op->regs;
	u32 pos, len;

	if (!primary) {
		smp_store_release(&op->parked, 1);
		while (!smp_load_acquire(&op->done))
			;
		goto out;
	}
	while (!smp_load_acquire(&op->parked))
		;

	while (readl(r + SPI1_CMD) & (SPI1_CMD_USR | SPI1_CMD_ST))
		;
	writel_relaxed(readl(r + SPI1_CTRL) & ~SPI1_CTRL_MODES, r + SPI1_CTRL);
	writel_relaxed(SPI1_CLOCK_DIV4, r + SPI1_CLOCK);

	op->ret = 0;
	if (op->cmd == NOR_RDID) {
		p4_spi1_run(r, NOR_RDID, SPI1_USER_MISO, 0, 0, 3, 0);
		op->result = readl(r + SPI1_W0) & 0xffffff;
		op->result |= p4_spi1_status(r) << 24;
	} else if (op->addr < P4_FLASH_FIRST || op->addr >= P4_FLASH_END) {
		op->ret = -EPERM;
	} else if (op->cmd == NOR_SE) {
		op->ret = p4_spi1_modify(r, NOR_SE, op->addr, op->data, 0);
	} else if (op->cmd == NOR_PP) {
		for (pos = 0; pos < op->len && !op->ret; pos += len) {
			len = op->len - pos;
			if (len > SPI1_FIFO)
				len = SPI1_FIFO;
			op->ret = p4_spi1_modify(r, NOR_PP, op->addr + pos,
						 op->data + pos / 4, len);
		}
	}
	smp_store_release(&op->done, 1);
out:
	/* Keep the return, which leads to flash, out of the loops' prefetch. */
	asm volatile("j 1f\n.balign 128\n.zero 128\n1: fence.i" ::: "memory");
}

static int p4_flash_stopped(void *arg)
{
	struct p4_flash_op *op = arg;
	void (*fn)(struct p4_flash_op *op, bool primary) = p4_flash_ram;

	fn(op, smp_processor_id() == op->cpu);
	return 0;
}

static int p4_flash_run(u32 cmd, u32 addr, u32 len, unsigned int *max_us)
{
	ktime_t t = ktime_get();
	unsigned int us;
	int ret;

	p4_op.cmd = cmd;
	p4_op.addr = addr;
	p4_op.len = len;
	p4_op.ret = -EIO;
	p4_op.done = 0;
	p4_op.parked = num_online_cpus() == 1;
	p4_op.cpu = cpumask_first(cpu_online_mask);
	ret = stop_machine(p4_flash_stopped, &p4_op, cpu_online_mask);
	us = ktime_us_delta(ktime_get(), t);
	if (max_us && us > *max_us)
		*max_us = us;
	return ret ?: p4_op.ret;
}

static int p4_flash_read(struct mtd_info *mtd, loff_t from, size_t len,
			 size_t *retlen, u_char *buf)
{
	struct p4_flash *flash = container_of(mtd, struct p4_flash, mtd);

	mutex_lock(&flash->lock);
	memcpy_fromio(buf, flash->window + from, len);
	mutex_unlock(&flash->lock);
	*retlen = len;
	return 0;
}

static int p4_flash_write(struct mtd_info *mtd, loff_t to, size_t len,
			  size_t *retlen, const u_char *buf)
{
	struct p4_flash *flash = container_of(mtd, struct p4_flash, mtd);
	int ret = 0;

	mutex_lock(&flash->lock);
	while (len) {
		u32 pos = to, i;
		u32 n = min_t(size_t, len, P4_FLASH_PAGE - pos % P4_FLASH_PAGE);

		memcpy(p4_op.data, buf, n);
		ret = p4_flash_run(NOR_PP, P4_FLASH_FIRST + pos, n, &write_max_us);
		if (!ret)
			ret = esp32p4_flash_cache_invalidate(P4_FLASH_WINDOW +
							     P4_FLASH_FIRST + pos, n);
		for (i = 0; i < n && !ret; i++)
			if (readb(flash->window + pos + i) != buf[i])
				ret = -EIO;
		if (ret) {
			dev_err(mtd->dev.parent, "write at %#x failed: %d\n",
				P4_FLASH_FIRST + pos, ret);
			break;
		}
		to += n;
		buf += n;
		len -= n;
		*retlen += n;
	}
	mutex_unlock(&flash->lock);
	return ret;
}

static int p4_flash_erase(struct mtd_info *mtd, struct erase_info *instr)
{
	struct p4_flash *flash = container_of(mtd, struct p4_flash, mtd);
	u32 pos = instr->addr, end = instr->addr + instr->len, i;
	int ret = 0;

	if ((pos | end) & (P4_FLASH_ERASESIZE - 1))
		return -EINVAL;

	for (; pos < end; pos += P4_FLASH_SECTOR) {
		mutex_lock(&flash->lock);
		ret = p4_flash_run(NOR_SE, P4_FLASH_FIRST + pos, 0, &erase_max_us);
		if (!ret)
			ret = esp32p4_flash_cache_invalidate(P4_FLASH_WINDOW +
							     P4_FLASH_FIRST + pos,
							     P4_FLASH_SECTOR);
		for (i = 0; i < P4_FLASH_SECTOR && !ret; i += 4)
			if (readl(flash->window + pos + i) != ~0u)
				ret = -EIO;
		mutex_unlock(&flash->lock);
		if (ret) {
			dev_err(mtd->dev.parent, "erase at %#x failed: %d\n",
				P4_FLASH_FIRST + pos, ret);
			instr->fail_addr = pos;
			return ret;
		}
		cond_resched();
	}
	return 0;
}

static int p4_flash_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct p4_flash *flash;
	struct resource *res;
	int ret;

	flash = devm_kzalloc(dev, sizeof(*flash), GFP_KERNEL);
	if (!flash)
		return -ENOMEM;
	p4_op.regs = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(p4_op.regs))
		return PTR_ERR(p4_op.regs);
	flash->window = devm_platform_get_and_ioremap_resource(pdev, 1, &res);
	if (IS_ERR(flash->window))
		return PTR_ERR(flash->window);
	if (res->start != P4_FLASH_WINDOW + P4_FLASH_FIRST ||
	    resource_size(res) != P4_FLASH_END - P4_FLASH_FIRST)
		return dev_err_probe(dev, -EINVAL, "unexpected window %pR\n", res);
	mutex_init(&flash->lock);
	if ((unsigned long)p4_flash_ram < PAGE_OFFSET ||
	    (unsigned long)&p4_op < PAGE_OFFSET)
		return dev_err_probe(dev, -EFAULT, "code not in RAM: %px\n", p4_flash_ram);

	flush_icache_range((unsigned long)p4_flash_ram,
			   (unsigned long)p4_flash_ram + SZ_4K);

	/* Bytes: manufacturer, type, log2(size), status register. */
	ret = p4_flash_run(NOR_RDID, 0, 0, NULL);
	if (ret)
		return ret;
	if (((p4_op.result >> 16) & 0xff) != ilog2(P4_FLASH_END) ||
	    (p4_op.result & 0xff) == 0xff || !(p4_op.result & 0xff))
		return dev_err_probe(dev, -ENODEV, "unexpected flash ID %#08x\n",
				     p4_op.result);
	if ((p4_op.result >> 24) & (NOR_SR_BP | NOR_SR_WIP))
		return dev_err_probe(dev, -EROFS, "flash is write-protected or busy, ID %#08x\n",
				     p4_op.result);

	flash->mtd.name = "config";
	flash->mtd.type = MTD_NORFLASH;
	flash->mtd.flags = MTD_CAP_NORFLASH;
	flash->mtd.size = resource_size(res);
	flash->mtd.erasesize = P4_FLASH_ERASESIZE;
	flash->mtd.writesize = 1;
	flash->mtd.writebufsize = P4_FLASH_PAGE;
	flash->mtd._read = p4_flash_read;
	flash->mtd._write = p4_flash_write;
	flash->mtd._erase = p4_flash_erase;
	flash->mtd.owner = THIS_MODULE;
	flash->mtd.dev.parent = dev;
	ret = mtd_device_register(&flash->mtd, NULL, 0);
	if (ret)
		return ret;
	dev_info(dev, "flash ID %#08x, %u KiB writable at %#x\n", p4_op.result,
		 (P4_FLASH_END - P4_FLASH_FIRST) / SZ_1K, P4_FLASH_FIRST);
	return 0;
}

static const struct of_device_id p4_flash_of_match[] = {
	{ .compatible = "m5stack,corep4x-config-flash" },
	{ }
};

static struct platform_driver p4_flash_driver = {
	.probe = p4_flash_probe,
	.driver = {
		.name = "esp32p4-flash",
		.of_match_table = p4_flash_of_match,
		.suppress_bind_attrs = true,
	},
};

/* Late: the rootfs must stay /dev/mtdblock0. */
static int __init p4_flash_init(void)
{
	return platform_driver_register(&p4_flash_driver);
}
late_initcall(p4_flash_init);

MODULE_DESCRIPTION("ESP32-P4 boot flash MTD driver");
MODULE_LICENSE("GPL");
