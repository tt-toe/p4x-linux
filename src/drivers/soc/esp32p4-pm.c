// SPDX-License-Identifier: GPL-2.0-only
/*
 * ESP32-P4 rev v3.x Hardware Light Sleep (platform_suspend_ops) for CoreP4X.
 *
 * Implements Clock-Gating Light Sleep (PD_CPU=0, PD_TOP=0, PD_CNNT=0,
 * PD_HPMEM=0, DCDC active): hardware retains CPU registers, all 32 PMP
 * entries, CLIC state, L1/L2 caches, and peripheral registers while PMU
 * stalls the HP cores and gates HP functional/APB clocks and PLLs.
 *
 * The critical PMU_SLEEP_REQ + wait loop executes entirely from always-on
 * LP SRAM (0x50109000) with zero Flash XIP or PSRAM accesses.
 *
 * Wakeup sources:
 *   - LP GPIO1 (LPG1, CST3530 touch INT, active-low)
 *   - LP Timer (0x50112000, calibrated against ktime at init)
 *
 * Register definitions from ESP-IDF soc/esp32p4/register/hw_ver3/.
 */
#define pr_fmt(fmt) "esp32p4-pm: " fmt

#include <linux/cpufreq.h>
#include <linux/delay.h>
#include <linux/init.h>
#include <linux/io.h>
#include <linux/kobject.h>
#include <linux/ktime.h>
#include <linux/math64.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/spinlock.h>
#include <linux/suspend.h>
#include <linux/sysfs.h>

#define P4_PMU_BASE			0x50115000u
#define P4_LP_TIMER_BASE		0x50112000u
#define P4_LP_GPIO_BASE			0x5012a000u
#define P4_LP_IOMUX_BASE		0x5012b000u
#define P4_CACHE_SYNC_BASE		0x3ff10098u
#define P4_PM_LPRAM_ADDR		0x50109000u
#define P4_PM_LPRAM_MAX			0x00000400u
#define P4_HP_CLKRST_BASE		0x500e6000u

/* HP_SYS_CLKRST root clock divider registers (ESP32-P4 hw_ver3) */
#define CLKRST_ROOT_CLK_CTRL0		0x04
#define CLKRST_ROOT_CLK_CTRL1		0x08
#define CLKRST_ROOT_CLK_CTRL2		0x0c
#define CLKRST_SOC_DIV_UPDATE		BIT(4)
#define CLKRST_CPU_DIV_SHIFT		5
#define CLKRST_CPU_DIV_MASK		(0xffu << 5)
#define CLKRST_CPU_NUM_MASK		(0xffu << 13)
#define CLKRST_CPU_DEN_MASK		(0xffu << 21)
#define CLKRST_MEM_DIV_MASK		0xffu
#define CLKRST_SYS_DIV_SHIFT		24
#define CLKRST_SYS_DIV_MASK		(0xffu << 24)
#define CLKRST_APB_DIV_SHIFT		16
#define CLKRST_APB_DIV_MASK		(0xffu << 16)

/* PMU HP_ACTIVE registers (hw_ver3 pmu_reg.h) */
#define PMU_HP_ACTIVE_DIG_POWER		0x000
#define PMU_HP_ACTIVE_ICG_HP_FUNC	0x004
#define PMU_HP_ACTIVE_ICG_HP_APB	0x008
#define PMU_HP_ACTIVE_HP_SYS_CNTL	0x010
#define PMU_HP_ACTIVE_HP_CK_POWER	0x014
#define PMU_HP_ACTIVE_BIAS		0x018
#define PMU_HP_ACTIVE_BACKUP		0x01c
#define PMU_HP_ACTIVE_SYSCLK		0x024
#define PMU_HP_ACTIVE_HP_REGULATOR0	0x028
#define PMU_HP_ACTIVE_XTAL		0x030

/* PMU HP_SLEEP registers */
#define PMU_HP_SLEEP_DIG_POWER		0x068
#define PMU_HP_SLEEP_ICG_HP_FUNC	0x06c
#define PMU_HP_SLEEP_ICG_HP_APB		0x070
#define PMU_HP_SLEEP_HP_SYS_CNTL	0x078
#define PMU_HP_SLEEP_HP_CK_POWER	0x07c
#define PMU_HP_SLEEP_BIAS		0x080
#define PMU_HP_SLEEP_BACKUP		0x084
#define PMU_HP_SLEEP_SYSCLK		0x08c
#define PMU_HP_SLEEP_HP_REGULATOR0	0x090
#define PMU_HP_SLEEP_XTAL		0x098
#define PMU_HP_SLEEP_LP_DIG_POWER	0x0a8
#define PMU_HP_SLEEP_LP_CK_POWER	0x0ac

/* PMU LP_SLEEP registers */
#define PMU_LP_SLEEP_XTAL		0x0bc
#define PMU_LP_SLEEP_LP_DIG_POWER	0x0c0
#define PMU_LP_SLEEP_LP_CK_POWER	0x0c4
#define PMU_LP_SLEEP_BIAS		0x0c8

/* PMU Sleep / Wakeup control & status */
#define PMU_SLP_WAKEUP_CNTL0		0x120	/* BIT(31): SLEEP_REQ */
#define PMU_SLP_WAKEUP_CNTL1		0x124	/* BIT(31): SLP_REJECT_EN, [30:0]: REJECT_ENA */
#define PMU_SLP_WAKEUP_CNTL2		0x128	/* [30:0]: WAKEUP_ENA */
#define PMU_SLP_WAKEUP_CNTL3		0x12c	/* [17:16] PRT_SEL, [15:8] HP_MIN, [7:0] LP_MIN */
#define PMU_SLP_WAKEUP_CNTL4		0x130	/* BIT(31): REJECT_CAUSE_CLR */
#define PMU_SLP_WAKEUP_STATUS0		0x144	/* [30:0]: WAKEUP_CAUSE */
#define PMU_SLP_WAKEUP_STATUS1		0x148	/* [30:0]: REJECT_CAUSE */
#define PMU_HP_INT_RAW			0x164	/* BIT(31): WAKEUP, BIT(30): REJECT */
#define PMU_HP_INT_CLR			0x170

/* PMU bitfields */
#define PMU_CK_I2C_ISO_EN		BIT(21)
#define PMU_CK_I2C_RETENTION		BIT(22)
#define PMU_CK_XPD_PLL_I2C_ALL		(0xfu << 23)
#define PMU_CK_XPD_PLL_ALL		(0xfu << 27)
#define PMU_SYS_PAUSE_WDT		BIT(28)
#define PMU_SYS_CPU_STALL		BIT(29)
#define PMU_SYSCLK_ICG_EN		BIT(27)
#define PMU_SYSCLK_SLP_SEL		BIT(28)
#define PMU_SYSCLK_ICG_SLP_SEL		BIT(29)
#define PMU_XTAL_XPD			BIT(31)
#define PMU_BIAS_DCM_MODE_MASK		(0x3u << 23)
#define PMU_BIAS_DCM_MODE_1		(0x1u << 23)
#define PMU_BIAS_XPD_BIAS		BIT(25)
#define PMU_BIAS_DBG_ATTEN_MASK		(0xfu << 26)
#define PMU_BIAS_PD_CUR			BIT(30)
#define PMU_BIAS_SLEEP			BIT(31)
#define PMU_LP_CK_XPD_FOSC		BIT(30)
#define PMU_LP_CK_PD_OSC		BIT(31)
#define PMU_INT_REJECT			BIT(30)
#define PMU_INT_WAKEUP			BIT(31)

/* PMU wakeup source bit positions (pmu_bit_defs.h) */
#define PMU_WAKEUP_LP_GPIO		BIT(9)
#define PMU_WAKEUP_LP_TIMER		BIT(13)

/* LP Timer registers (hw_ver3 lp_timer_reg.h) */
#define LP_TIMER_TAR0_LOW		0x00
#define LP_TIMER_TAR0_HIGH		0x04
#define LP_TIMER_TAR0_EN		BIT(31)
#define LP_TIMER_UPDATE			0x10
#define LP_TIMER_UPDATE_TRIG		BIT(28)
#define LP_TIMER_MAIN_BUF0_LOW		0x14
#define LP_TIMER_MAIN_BUF0_HIGH		0x18
#define LP_TIMER_INT_CLR		0x34
#define LP_TIMER_WAKEUP_CLR		BIT(31)

/* LP GPIO / LP IOMUX registers (hw_ver3 lp_gpio_reg.h) */
#define LP_GPIO_IN			0x30
#define LP_GPIO_PIN1			0x38
#define LP_GPIO_PIN_WAKEUP_EN		BIT(0)
#define LP_GPIO_PIN_INT_TYPE_LOW	(4u << 1)
#define LP_GPIO_PIN_INT_MASK		(0x7u << 1)
#define LP_GPIO_PIN_EDGE_CLR		BIT(5)
#define LP_IOMUX_PAD1			0x0c	/* 8 + 4 * 1 */
#define LP_PAD_MUX_LP			BIT(4)
#define LP_PAD_INPUT_EN			BIT(10)

extern const u8 esp32p4_lpram_sleep_stub[];
extern const u8 esp32p4_lpram_sleep_stub_end[];

/*
 * Self-contained LP SRAM sleep stub: zero Flash XIP, zero PSRAM, zero stack.
 *   a0 = PMU base (0x50115000)
 *   a1 = CACHE_SYNC base (0x3ff10098)
 * Returns PMU_HP_INT_RAW in a0.
 */
asm(".pushsection .text,\"ax\"\n"
    ".balign 4\n"
    ".global esp32p4_lpram_sleep_stub, esp32p4_lpram_sleep_stub_end\n"
    "esp32p4_lpram_sleep_stub:\n"
    /* 1. Writeback entire L1 D-cache */
    "sw zero, 8(a1)\n"
    "sw zero, 12(a1)\n"
    "li t0, 0x10\n"
    "sw t0, 4(a1)\n"
    "li t0, 0x04\n"
    "sw t0, 0(a1)\n"
    "1: lw t1, 0(a1)\n"
    "andi t1, t1, 0x10\n"
    "beqz t1, 1b\n"
    "fence iorw, iorw\n"
    /* 2. Clear PMU wakeup/reject raw status and reject cause */
    "li t0, 0xc0000000\n"
    "sw t0, 0x170(a0)\n"
    "li t0, 0x80000000\n"
    "sw t0, 0x130(a0)\n"
    "fence iorw, iorw\n"
    /* 3. Trigger PMU HP_SLEEP entry */
    "sw t0, 0x120(a0)\n"
    "fence iorw, iorw\n"
    /* 4. Spin in LP SRAM until PMU signals WAKEUP or REJECT */
    "li t2, 0xc0000000\n"
    "2: lw t1, 0x164(a0)\n"
    "and t3, t1, t2\n"
    "beqz t3, 2b\n"
    /* 5. Margin for clock/PLL switch before returning to Flash/PSRAM */
    "li t0, 2000\n"
    "3: addi t0, t0, -1\n"
    "bnez t0, 3b\n"
    "fence iorw, iorw\n"
    "fence.i\n"
    "mv a0, t1\n"
    "ret\n"
    "esp32p4_lpram_sleep_stub_end:\n"
    ".popsection\n");

static void __iomem *p4_pmu;
static void __iomem *p4_lp_timer;
static void __iomem *p4_lp_gpio;
static void __iomem *p4_lp_iomux;

static u32 p4_lp_timer_hz = 136000;
static unsigned int p4_wakeup_gpio1 = 1;
static unsigned int p4_wakeup_timer_ms;
/* 0 = ICG clock-gate (keep PLL+XTAL, default), 1 = gate PLL (keep XTAL), 2 = gate PLL+XTAL */
static unsigned int p4_sleep_mode;

static u32 p4_last_raw;
static u32 p4_last_cause;
static u32 p4_last_reject;
static unsigned int p4_sleep_count;

static u64 p4_lp_timer_read(void)
{
	u32 lo, hi;

	writel(LP_TIMER_UPDATE_TRIG, p4_lp_timer + LP_TIMER_UPDATE);
	udelay(100);
	lo = readl(p4_lp_timer + LP_TIMER_MAIN_BUF0_LOW);
	hi = readl(p4_lp_timer + LP_TIMER_MAIN_BUF0_HIGH) & 0xffffu;
	return ((u64)hi << 32) | lo;
}

static void p4_lp_timer_calibrate(void)
{
	u64 t0, t1, dt_ns, ticks, hz;

	t0 = p4_lp_timer_read();
	dt_ns = ktime_get_ns();
	mdelay(20);
	t1 = p4_lp_timer_read();
	dt_ns = ktime_get_ns() - dt_ns;

	ticks = t1 - t0;
	if (dt_ns > 0 && ticks > 0) {
		hz = div64_u64(ticks * NSEC_PER_SEC, dt_ns);
		if (hz >= 10000 && hz <= 500000)
			p4_lp_timer_hz = (u32)hz;
	}
	pr_info("LP timer calibrated at %u Hz (delta %llu ticks in %llu us)\n",
		p4_lp_timer_hz, ticks, div64_u64(dt_ns, 1000));
}

static void p4_lp_timer_arm_ms(unsigned int ms)
{
	u64 now, delta, target;

	writel(0, p4_lp_timer + LP_TIMER_TAR0_HIGH);
	writel(LP_TIMER_WAKEUP_CLR, p4_lp_timer + LP_TIMER_INT_CLR);
	now = p4_lp_timer_read();
	delta = div_u64((u64)ms * p4_lp_timer_hz, 1000);
	if (delta < 16)
		delta = 16;
	target = (now + delta) & 0xffffffffffffULL;
	writel((u32)target, p4_lp_timer + LP_TIMER_TAR0_LOW);
	writel((u32)((target >> 32) & 0xffffu) | LP_TIMER_TAR0_EN,
	       p4_lp_timer + LP_TIMER_TAR0_HIGH);
}

static void p4_lp_timer_disarm(void)
{
	writel(0, p4_lp_timer + LP_TIMER_TAR0_HIGH);
	writel(LP_TIMER_WAKEUP_CLR, p4_lp_timer + LP_TIMER_INT_CLR);
}

static void p4_pmu_configure_sleep(void)
{
	u32 act_ck, act_bias, act_reg0, lp_ck;
	u32 slp_ck, slp_bias;

	/*
	 * Ensure HP_ACTIVE power/clock/bias settings match ESP-IDF pmu_init()
	 * before PMU ever transitions HP_ACTIVE -> HP_SLEEP -> HP_ACTIVE.
	 * Critical on rev3.2: SPL leaves HP_ACTIVE_BIAS.DCM_MODE=0, which
	 * would shut down the DCDC on wake while HP LDO XPD=0!
	 */
	writel(0, p4_pmu + PMU_HP_ACTIVE_DIG_POWER);
	writel(0, p4_pmu + PMU_HP_ACTIVE_HP_SYS_CNTL);
	writel(0, p4_pmu + PMU_HP_ACTIVE_BACKUP);
	act_ck = readl(p4_pmu + PMU_HP_ACTIVE_HP_CK_POWER);
	writel(act_ck | PMU_CK_XPD_PLL_I2C_ALL | PMU_CK_XPD_PLL_ALL,
	       p4_pmu + PMU_HP_ACTIVE_HP_CK_POWER);
	writel(0xffffffffu, p4_pmu + PMU_HP_ACTIVE_ICG_HP_FUNC);
	writel(0xffffffffu, p4_pmu + PMU_HP_ACTIVE_ICG_HP_APB);
	writel(PMU_SYSCLK_ICG_EN, p4_pmu + PMU_HP_ACTIVE_SYSCLK);
	writel(PMU_XTAL_XPD, p4_pmu + PMU_HP_ACTIVE_XTAL);

	/* Keep DCDC (DCM_MODE=1) and analog bias (XPD_BIAS=1) on in BOTH states. */
	act_bias = readl(p4_pmu + PMU_HP_ACTIVE_BIAS);
	slp_bias = (act_bias & ~(PMU_BIAS_DCM_MODE_MASK | PMU_BIAS_DBG_ATTEN_MASK |
				 PMU_BIAS_PD_CUR | PMU_BIAS_SLEEP)) |
		   PMU_BIAS_DCM_MODE_1 | PMU_BIAS_XPD_BIAS;
	writel(slp_bias, p4_pmu + PMU_HP_ACTIVE_BIAS);
	writel(slp_bias, p4_pmu + PMU_HP_SLEEP_BIAS);
	writel(PMU_BIAS_XPD_BIAS, p4_pmu + PMU_LP_SLEEP_BIAS);

	/* Keep all HP power domains and DCDC ON (clock-gating Light Sleep). */
	writel(0, p4_pmu + PMU_HP_SLEEP_DIG_POWER);
	writel(0, p4_pmu + PMU_HP_SLEEP_BACKUP);
	writel(0, p4_pmu + PMU_HP_SLEEP_ICG_HP_FUNC);
	writel(0, p4_pmu + PMU_HP_SLEEP_ICG_HP_APB);
	writel(PMU_SYS_PAUSE_WDT | PMU_SYS_CPU_STALL,
	       p4_pmu + PMU_HP_SLEEP_HP_SYS_CNTL);
	writel(PMU_SYSCLK_SLP_SEL | PMU_SYSCLK_ICG_SLP_SEL,
	       p4_pmu + PMU_HP_SLEEP_SYSCLK);

	act_reg0 = readl(p4_pmu + PMU_HP_ACTIVE_HP_REGULATOR0);
	writel(act_reg0, p4_pmu + PMU_HP_SLEEP_HP_REGULATOR0);

	/* Clock / XTAL gating level controlled by p4_sleep_mode. */
	if (p4_sleep_mode == 0) {
		slp_ck = PMU_CK_XPD_PLL_I2C_ALL | PMU_CK_XPD_PLL_ALL;
		writel(PMU_XTAL_XPD, p4_pmu + PMU_HP_SLEEP_XTAL);
		writel(PMU_XTAL_XPD, p4_pmu + PMU_LP_SLEEP_XTAL);
	} else if (p4_sleep_mode == 1) {
		slp_ck = PMU_CK_I2C_ISO_EN | PMU_CK_I2C_RETENTION |
			 PMU_CK_XPD_PLL_I2C_ALL;
		writel(PMU_XTAL_XPD, p4_pmu + PMU_HP_SLEEP_XTAL);
		writel(PMU_XTAL_XPD, p4_pmu + PMU_LP_SLEEP_XTAL);
	} else {
		slp_ck = PMU_CK_I2C_ISO_EN | PMU_CK_I2C_RETENTION |
			 PMU_CK_XPD_PLL_I2C_ALL;
		writel(0, p4_pmu + PMU_HP_SLEEP_XTAL);
		writel(0, p4_pmu + PMU_LP_SLEEP_XTAL);
	}
	writel(slp_ck, p4_pmu + PMU_HP_SLEEP_HP_CK_POWER);

	/* Keep LP peripherals, LP SRAM, and slow/fast LP clocks alive. */
	writel(0, p4_pmu + PMU_HP_SLEEP_LP_DIG_POWER);
	writel(0, p4_pmu + PMU_LP_SLEEP_LP_DIG_POWER);
	lp_ck = readl(p4_pmu + PMU_HP_SLEEP_LP_CK_POWER);
	lp_ck = (lp_ck & ~PMU_LP_CK_PD_OSC) | PMU_LP_CK_XPD_FOSC;
	writel(lp_ck, p4_pmu + PMU_HP_SLEEP_LP_CK_POWER);
	writel(lp_ck, p4_pmu + PMU_LP_SLEEP_LP_CK_POWER);

	/* Minimum sleep cycles and HP/LP sleep protect mode. */
	writel((2u << 16) | (10u << 8) | 10u, p4_pmu + PMU_SLP_WAKEUP_CNTL3);
}

static int esp32p4_pm_valid(suspend_state_t state)
{
	return state == PM_SUSPEND_MEM;
}

static int esp32p4_pm_enter(suspend_state_t state)
{
	size_t stub_len = esp32p4_lpram_sleep_stub_end - esp32p4_lpram_sleep_stub;
	u32 (*stub)(u32 pmu_base, u32 cache_sync_base);
	u32 wakeup_ena = 0;
	u32 saved_lp_pad1 = 0, saved_lp_pin1 = 0;
	u32 raw;

	if (state != PM_SUSPEND_MEM)
		return -EINVAL;
	if (!p4_wakeup_gpio1 && !p4_wakeup_timer_ms) {
		pr_warn("refusing Light Sleep with no wakeup source enabled\n");
		return -EINVAL;
	}
	if (!stub_len || stub_len > P4_PM_LPRAM_MAX)
		return -EINVAL;

	p4_pmu_configure_sleep();

	if (p4_wakeup_gpio1) {
		saved_lp_pad1 = readl(p4_lp_iomux + LP_IOMUX_PAD1);
		saved_lp_pin1 = readl(p4_lp_gpio + LP_GPIO_PIN1);
		writel(saved_lp_pad1 | LP_PAD_MUX_LP | LP_PAD_INPUT_EN,
		       p4_lp_iomux + LP_IOMUX_PAD1);
		writel((saved_lp_pin1 & ~(LP_GPIO_PIN_INT_MASK | LP_GPIO_PIN_WAKEUP_EN)) |
		       LP_GPIO_PIN_INT_TYPE_LOW | LP_GPIO_PIN_WAKEUP_EN,
		       p4_lp_gpio + LP_GPIO_PIN1);
		wakeup_ena |= PMU_WAKEUP_LP_GPIO;
	}

	if (p4_wakeup_timer_ms) {
		p4_lp_timer_arm_ms(p4_wakeup_timer_ms);
		wakeup_ena |= PMU_WAKEUP_LP_TIMER;
	}

	writel(wakeup_ena, p4_pmu + PMU_SLP_WAKEUP_CNTL2);
	writel(BIT(31) | wakeup_ena, p4_pmu + PMU_SLP_WAKEUP_CNTL1);

	memcpy_toio((void __iomem *)P4_PM_LPRAM_ADDR,
		    esp32p4_lpram_sleep_stub, stub_len);
	asm volatile("fence iorw, iorw\n\tfence.i" ::: "memory");

	stub = (u32 (*)(u32, u32))P4_PM_LPRAM_ADDR;
	raw = stub(P4_PMU_BASE, P4_CACHE_SYNC_BASE);

	p4_last_raw = raw;
	p4_last_cause = readl(p4_pmu + PMU_SLP_WAKEUP_STATUS0);
	p4_last_reject = readl(p4_pmu + PMU_SLP_WAKEUP_STATUS1);
	p4_sleep_count++;

	writel(PMU_INT_WAKEUP | PMU_INT_REJECT, p4_pmu + PMU_HP_INT_CLR);
	writel(0, p4_pmu + PMU_SLP_WAKEUP_CNTL2);
	writel(0, p4_pmu + PMU_SLP_WAKEUP_CNTL1);

	if (p4_wakeup_gpio1) {
		writel((saved_lp_pin1 & ~(LP_GPIO_PIN_INT_MASK | LP_GPIO_PIN_WAKEUP_EN)) |
		       LP_GPIO_PIN_EDGE_CLR, p4_lp_gpio + LP_GPIO_PIN1);
		writel(saved_lp_pad1, p4_lp_iomux + LP_IOMUX_PAD1);
	}
	if (p4_wakeup_timer_ms) {
		p4_lp_timer_disarm();
		p4_wakeup_timer_ms = 0;
	}

	return 0;
}

static const struct platform_suspend_ops esp32p4_suspend_ops = {
	.valid = esp32p4_pm_valid,
	.enter = esp32p4_pm_enter,
};

/* --- /sys/power/p4_* attributes --- */

static ssize_t p4_wakeup_cause_show(struct kobject *kobj,
				    struct kobj_attribute *attr, char *buf)
{
	const char *name = "none";

	if (p4_last_raw & PMU_INT_REJECT)
		name = "reject";
	else if (p4_last_cause & PMU_WAKEUP_LP_GPIO)
		name = "gpio1";
	else if (p4_last_cause & PMU_WAKEUP_LP_TIMER)
		name = "timer";
	else if (p4_last_cause)
		name = "other";

	return sysfs_emit(buf, "%s cause=0x%08x reject=0x%08x raw=0x%08x count=%u\n",
			  name, p4_last_cause, p4_last_reject,
			  p4_last_raw, p4_sleep_count);
}
static struct kobj_attribute p4_wakeup_cause_attr = __ATTR_RO(p4_wakeup_cause);

static ssize_t p4_wakeup_timer_ms_show(struct kobject *kobj,
				       struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%u\n", p4_wakeup_timer_ms);
}

static ssize_t p4_wakeup_timer_ms_store(struct kobject *kobj,
					struct kobj_attribute *attr,
					const char *buf, size_t count)
{
	unsigned int val;

	if (kstrtouint(buf, 0, &val))
		return -EINVAL;
	p4_wakeup_timer_ms = val;
	return count;
}
static struct kobj_attribute p4_wakeup_timer_ms_attr = __ATTR_RW(p4_wakeup_timer_ms);

static ssize_t p4_wakeup_gpio1_show(struct kobject *kobj,
				    struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%u\n", p4_wakeup_gpio1);
}

static ssize_t p4_wakeup_gpio1_store(struct kobject *kobj,
				     struct kobj_attribute *attr,
				     const char *buf, size_t count)
{
	unsigned int val;

	if (kstrtouint(buf, 0, &val) || val > 1)
		return -EINVAL;
	p4_wakeup_gpio1 = val;
	return count;
}
static struct kobj_attribute p4_wakeup_gpio1_attr = __ATTR_RW(p4_wakeup_gpio1);

static ssize_t p4_sleep_mode_show(struct kobject *kobj,
				  struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%u\n", p4_sleep_mode);
}

static ssize_t p4_sleep_mode_store(struct kobject *kobj,
				   struct kobj_attribute *attr,
				   const char *buf, size_t count)
{
	unsigned int val;

	if (kstrtouint(buf, 0, &val) || val > 2)
		return -EINVAL;
	p4_sleep_mode = val;
	return count;
}
static struct kobj_attribute p4_sleep_mode_attr = __ATTR_RW(p4_sleep_mode);

static struct attribute *p4_pm_attrs[] = {
	&p4_wakeup_cause_attr.attr,
	&p4_wakeup_timer_ms_attr.attr,
	&p4_wakeup_gpio1_attr.attr,
	&p4_sleep_mode_attr.attr,
	NULL,
};

static const struct attribute_group p4_pm_attr_group = {
	.attrs = p4_pm_attrs,
};

#ifdef CONFIG_CPU_FREQ
extern spinlock_t esp32p4_clkrst_lock;
static void __iomem *p4_clkrst;
static unsigned int p4_cur_khz = 400000;

/*
 * ESP32-P4 rev3 CPLL = 400 MHz operating points (ESP-IDF rtc_clk.c):
 *   400 MHz: cpu_div=1, mem_div=2 (200 MHz), sys_div=1 (200 MHz), apb_div=2 (100 MHz)
 *   200 MHz: cpu_div=2, mem_div=1 (200 MHz), sys_div=1 (200 MHz), apb_div=2 (100 MHz)
 * MEM_CLK (200 MHz), SYS_CLK (200 MHz), APB_CLK (100 MHz), SPLL/MPLL/SYSTIMER
 * all stay at their nominal frequencies across both operating points.
 * (100 MHz drops MEM_CLK/SYS_CLK to 100 MHz and triggers bus faults under active
 * SMP + PSRAM + DSI VDMA traffic, so it is intentionally omitted.)
 */
struct p4_opp {
	unsigned int freq_khz;
	u8 cpu_div;
	u8 mem_div;
	u8 sys_div;
	u8 apb_div;
};

static const struct p4_opp p4_opps[] = {
	{ 200000, 2, 1, 1, 2 },
	{ 400000, 1, 2, 1, 2 },
};

static struct cpufreq_frequency_table p4_freq_table[] = {
	{ .driver_data = 0, .frequency = 200000 },
	{ .driver_data = 1, .frequency = 400000 },
	{ .frequency = CPUFREQ_TABLE_END },
};

static void p4_clk_bus_update(void)
{
	u32 v = readl(p4_clkrst + CLKRST_ROOT_CLK_CTRL0);
	int i;

	writel(v | CLKRST_SOC_DIV_UPDATE, p4_clkrst + CLKRST_ROOT_CLK_CTRL0);
	for (i = 0; i < 1000; i++) {
		if (!(readl(p4_clkrst + CLKRST_ROOT_CLK_CTRL0) & CLKRST_SOC_DIV_UPDATE))
			break;
		cpu_relax();
	}
}

static void p4_clk_set_cpu_div(u8 div)
{
	u32 v = readl(p4_clkrst + CLKRST_ROOT_CLK_CTRL0);

	v &= ~(CLKRST_CPU_DIV_MASK | CLKRST_CPU_NUM_MASK | CLKRST_CPU_DEN_MASK);
	v |= (u32)(div - 1) << CLKRST_CPU_DIV_SHIFT;
	writel(v, p4_clkrst + CLKRST_ROOT_CLK_CTRL0);
}

static void p4_clk_set_mem_div(u8 div)
{
	u32 v = readl(p4_clkrst + CLKRST_ROOT_CLK_CTRL1);

	v = (v & ~CLKRST_MEM_DIV_MASK) | (u32)(div - 1);
	writel(v, p4_clkrst + CLKRST_ROOT_CLK_CTRL1);
}

static unsigned int p4_cpufreq_get(unsigned int cpu)
{
	u32 r0, cpu_div;

	if (!p4_clkrst)
		return p4_cur_khz;
	r0 = readl(p4_clkrst + CLKRST_ROOT_CLK_CTRL0);
	cpu_div = ((r0 & CLKRST_CPU_DIV_MASK) >> CLKRST_CPU_DIV_SHIFT) + 1;
	return cpu_div ? (400000u / cpu_div) : 400000u;
}

static int p4_cpufreq_target_index(struct cpufreq_policy *policy, unsigned int index)
{
	const struct p4_opp *opp;
	unsigned long flags;
	unsigned int cur_khz;

	if (index >= ARRAY_SIZE(p4_opps))
		return -EINVAL;
	opp = &p4_opps[index];

	spin_lock_irqsave(&esp32p4_clkrst_lock, flags);
	cur_khz = p4_cpufreq_get(0);
	if (opp->freq_khz == cur_khz) {
		spin_unlock_irqrestore(&esp32p4_clkrst_lock, flags);
		return 0;
	}
	/*
	 * Match ESP-IDF rtc_clk.c ordering so MEM_CLK never exceeds 200 MHz.
	 * SYS_DIV (1) and APB_DIV (2) remain untouched across 200/400 MHz.
	 */
	if (opp->freq_khz > cur_khz) {
		p4_clk_set_mem_div(opp->mem_div);
		p4_clk_bus_update();
		p4_clk_set_cpu_div(opp->cpu_div);
		p4_clk_bus_update();
	} else {
		p4_clk_set_cpu_div(opp->cpu_div);
		p4_clk_bus_update();
		p4_clk_set_mem_div(opp->mem_div);
		p4_clk_bus_update();
	}
	p4_cur_khz = opp->freq_khz;
	spin_unlock_irqrestore(&esp32p4_clkrst_lock, flags);
	return 0;
}

static int p4_cpufreq_init(struct cpufreq_policy *policy)
{
	/* Both HP cores share a single root CPU clock divider */
	cpumask_copy(policy->cpus, cpu_possible_mask);
	policy->cpuinfo.transition_latency = 50000; /* 50 us */
	policy->freq_table = p4_freq_table;
	return 0;
}

static struct cpufreq_driver esp32p4_cpufreq_driver = {
	.name		= "esp32p4-cpufreq",
	.flags		= CPUFREQ_NEED_INITIAL_FREQ_CHECK,
	.verify		= cpufreq_generic_frequency_table_verify,
	.target_index	= p4_cpufreq_target_index,
	.get		= p4_cpufreq_get,
	.init		= p4_cpufreq_init,
};
#endif /* CONFIG_CPU_FREQ */

static int __init esp32p4_pm_init(void)
{
	int ret;

	if (!of_machine_is_compatible("espressif,esp32p4"))
		return 0;

	p4_pmu = ioremap(P4_PMU_BASE, 0x400);
	p4_lp_timer = ioremap(P4_LP_TIMER_BASE, 0x100);
	p4_lp_gpio = ioremap(P4_LP_GPIO_BASE, 0x100);
	p4_lp_iomux = ioremap(P4_LP_IOMUX_BASE, 0x100);
	if (!p4_pmu || !p4_lp_timer || !p4_lp_gpio || !p4_lp_iomux) {
		pr_err("failed to ioremap PMU/LP registers\n");
		return -ENOMEM;
	}

	p4_lp_timer_calibrate();

	pr_info("PMU active ck=0x%08x bias=0x%08x sysclk=0x%08x reg0=0x%08x xtal=0x%08x\n",
		readl(p4_pmu + PMU_HP_ACTIVE_HP_CK_POWER),
		readl(p4_pmu + PMU_HP_ACTIVE_BIAS),
		readl(p4_pmu + PMU_HP_ACTIVE_SYSCLK),
		readl(p4_pmu + PMU_HP_ACTIVE_HP_REGULATOR0),
		readl(p4_pmu + PMU_HP_ACTIVE_XTAL));

	suspend_set_ops(&esp32p4_suspend_ops);

	ret = sysfs_create_group(power_kobj, &p4_pm_attr_group);
	if (ret)
		pr_warn("failed to create /sys/power/p4_* attributes: %d\n", ret);

	pr_info("ESP32-P4 rev3 Clock-Gating Light Sleep registered (LP SRAM stub %zu bytes)\n",
		(size_t)(esp32p4_lpram_sleep_stub_end - esp32p4_lpram_sleep_stub));

#ifdef CONFIG_CPU_FREQ
	p4_clkrst = ioremap(P4_HP_CLKRST_BASE, 0x40);
	if (p4_clkrst) {
		p4_cur_khz = p4_cpufreq_get(0);
		ret = cpufreq_register_driver(&esp32p4_cpufreq_driver);
		if (ret)
			pr_warn("failed to register esp32p4-cpufreq: %d\n", ret);
		else
			pr_info("esp32p4-cpufreq registered (200/400 MHz, boot=%u kHz)\n",
				p4_cur_khz);
	}
#endif
	return 0;
}
late_initcall(esp32p4_pm_init);
