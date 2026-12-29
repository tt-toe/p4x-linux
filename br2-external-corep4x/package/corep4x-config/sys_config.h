// SPDX-License-Identifier: GPL-2.0-only
#ifndef COREP4X_SYS_CONFIG_H
#define COREP4X_SYS_CONFIG_H

#include <time.h>

#define SYS_MAX_SVCS 16
#define SYS_MAX_BT   24

struct bt_dev {
	char addr[18];
	char name[36];
	int rssi;
	int addr_type; /* 0=Public, 1=Random */
};

struct svc_entry {
	char name[32];
	char runlevel[16]; /* "default" or "x11" */
	int running;
	int enabled;
};

struct sys_state {
	/* Environment */
	int in_chroot;
	char etc_dir[128];

	/* Bluetooth (hci0 via ESP-Hosted) */
	int bt_avail;
	int bt_up;
	char bt_addr[18];
	struct bt_dev bt_devs[SYS_MAX_BT];
	int nbt_devs;

	/* Display */
	int bl_avail;
	int bl_cur;
	int bl_max;
	int bl_pct;
	int x11_autostart;
	char x11_user[32];

	/* Audio (ES8311 + ES7210) */
	int audio_avail;
	int dac_vol;    /* 0..255 */
	int dac_max;
	int mic1_gain;  /* 0..14 */
	int mic1_max;
	int mic2_gain;  /* 0..14 */
	int mic2_max;

	/* System */
	char hostname[65];
	char tz[48];
	int rtc_avail;
	long mem_total_kb;
	long mem_avail_kb;
	long uptime_sec;
	long flash_free_kb;
	int data_mounted;

	/* Services */
	struct svc_entry svcs[SYS_MAX_SVCS];
	int nsvcs;

	/* Power & sleep */
	int pmic_avail;
	int pwr_src;      /* 0=5VIN, 1=5VINOUT, 2=BAT */
	int vbat_mv;
	int vin_mv;
	int v5inout_mv;
	int cpu_freq_avail;
	int cpu_cur_mhz;
	char cpu_gov[20];
	int sleep1_sec;   /* Light Sleep idle timeout (0=Off) */
	int sleep2_sec;   /* Deep Sleep timeout after Light Sleep (0=Off) */
	int sleep_on_usb; /* 0=Keep awake on USB, 1=Allow sleep */
	int wake_rtc_min; /* 0=Off, or minutes for RTC wake alarm */

	char status[80];
};

void sys_init(struct sys_state *s);
void sys_refresh(struct sys_state *s);

/* Bluetooth */
int sys_bt_set_power(struct sys_state *s, int on);
int sys_bt_scan(struct sys_state *s);

/* Display */
int sys_set_backlight_pct(struct sys_state *s, int pct);
int sys_set_x11_autostart(struct sys_state *s, int on);
int sys_toggle_x11_user(struct sys_state *s);
int sys_save_display_defaults(struct sys_state *s);

/* Audio */
int sys_set_dac_vol(struct sys_state *s, int val);
int sys_set_mic1_gain(struct sys_state *s, int val);
int sys_set_mic2_gain(struct sys_state *s, int val);
int sys_save_audio_defaults(struct sys_state *s);

/* System */
int sys_set_hostname(struct sys_state *s, const char *name);
int sys_set_utc_time(struct sys_state *s, const char *ymdhms); /* "YYYY-MM-DD HH:MM" */
int sys_cycle_tz(struct sys_state *s, int dir);

/* Services */
int sys_svc_toggle_boot(struct sys_state *s, int idx);
int sys_svc_toggle_run(struct sys_state *s, int idx);

/* Power & sleep */
int sys_cycle_cpu_gov(struct sys_state *s, int dir);
int sys_cycle_sleep1(struct sys_state *s, int dir);
int sys_cycle_sleep2(struct sys_state *s, int dir);
int sys_toggle_sleep_on_usb(struct sys_state *s);
int sys_cycle_wake_rtc(struct sys_state *s, int dir);
int sys_trigger_sleep1(struct sys_state *s);
int sys_trigger_power(struct sys_state *s, const char *action); /* "standby"|"reboot"|"poweroff" */

const char *sys_pwr_src_name(int src);
void sys_fmt_duration(int sec, char *buf, size_t n);

#endif
