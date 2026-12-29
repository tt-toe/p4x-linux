// SPDX-License-Identifier: GPL-2.0-only
/*
 * Shared dynamic OS configuration backend for CoreP4X (config-x11 & config-tui).
 */
#define _GNU_SOURCE
#include "sys_config.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/rtc.h>
#include <sound/asound.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define LEN(a) ((int)(sizeof(a) / sizeof((a)[0])))

static const char *const tz_presets[] = {
	"UTC", "JST-9", "EST5EDT", "PST8PDT", "CET-1CEST",
};

static const char *const cpu_gov_presets[] = {
	"ondemand", "performance", "powersave",
};

static const int sleep1_presets[] = { 0, 30, 60, 120, 300, 600, 900 };
static const int sleep2_presets[] = { 0, 60, 300, 600, 1800, 3600 };
static const int wake_rtc_presets[] = { 0, 5, 15, 30, 60 };

static const char *cfg_root(void)
{
	const char *r = getenv("COREP4X_CFG_ROOT");

	return (r && r[0]) ? r : "";
}

static void mkpath(char *out, size_t n, const char *sub)
{
	snprintf(out, n, "%s%s", cfg_root(), sub);
}

static int read_int_file(const char *path, int *out)
{
	FILE *f = fopen(path, "r");
	int v;

	if (!f)
		return -1;
	if (fscanf(f, "%d", &v) != 1) {
		fclose(f);
		return -1;
	}
	fclose(f);
	*out = v;
	return 0;
}

static int read_str_file(const char *path, char *buf, size_t n)
{
	FILE *f = fopen(path, "r");
	size_t l;

	if (!f)
		return -1;
	if (!fgets(buf, (int)n, f)) {
		fclose(f);
		buf[0] = '\0';
		return -1;
	}
	fclose(f);
	l = strlen(buf);
	while (l > 0 && (buf[l - 1] == '\n' || buf[l - 1] == '\r' || buf[l - 1] == ' '))
		buf[--l] = '\0';
	return 0;
}

static int write_str_file(const char *path, const char *val)
{
	FILE *f = fopen(path, "w");

	if (!f)
		return -1;
	if (fputs(val, f) == EOF) {
		fclose(f);
		return -1;
	}
	return fclose(f) == 0 ? 0 : -1;
}

static int read_kv(const char *path, const char *key, char *out, size_t n)
{
	FILE *f = fopen(path, "r");
	char line[160];
	size_t klen = strlen(key);

	if (!f)
		return -1;
	while (fgets(line, sizeof(line), f)) {
		char *p = line;
		size_t l;

		while (*p == ' ' || *p == '\t')
			p++;
		if (*p == '#' || *p == '\n' || !*p)
			continue;
		if (!strncmp(p, key, klen) && p[klen] == '=') {
			p += klen + 1;
			l = strlen(p);
			while (l > 0 && (p[l - 1] == '\n' || p[l - 1] == '\r'))
				p[--l] = '\0';
			if (l >= 2 && ((p[0] == '"' && p[l - 1] == '"') ||
				       (p[0] == '\'' && p[l - 1] == '\''))) {
				p[l - 1] = '\0';
				p++;
			}
			snprintf(out, n, "%s", p);
			fclose(f);
			return 0;
		}
	}
	fclose(f);
	return -1;
}

/* Invoke setuid-root helper (or custom helper in tests) */
static int run_helper(struct sys_state *s, const char *a1, const char *a2,
		      const char *a3, const char *a4)
{
	const char *helper = getenv("COREP4X_CFG_HELPER");
	const char *argv[6];
	pid_t pid;
	int st = 0;

	if (!helper || !helper[0])
		helper = "/usr/libexec/corep4x-cfg-helper";
	argv[0] = helper;
	argv[1] = a1;
	argv[2] = a2;
	argv[3] = a3;
	argv[4] = a4;
	argv[5] = NULL;

	pid = fork();
	if (pid < 0) {
		snprintf(s->status, sizeof(s->status), "fork failed");
		return -1;
	}
	if (pid == 0) {
		execv(helper, (char *const *)argv);
		_exit(127);
	}
	if (waitpid(pid, &st, 0) < 0 || !WIFEXITED(st) || WEXITSTATUS(st) != 0) {
		snprintf(s->status, sizeof(s->status), "Operation failed (rc=%d)",
			 WIFEXITED(st) ? WEXITSTATUS(st) : -1);
		return -1;
	}
	return 0;
}

/* ---- Direct ALSA control ioctls (zero alsa-lib dependency) ---- */

static int alsa_ctl_rw(const char *name, int write, int *val, int *max_out)
{
	char dev[160];
	struct snd_ctl_elem_info info;
	struct snd_ctl_elem_value ev;
	int fd, i;

	mkpath(dev, sizeof(dev), "/dev/snd/controlC0");
	fd = open(dev, O_RDWR | O_CLOEXEC);
	if (fd < 0)
		return -1;

	memset(&info, 0, sizeof(info));
	info.id.iface = SNDRV_CTL_ELEM_IFACE_MIXER;
	snprintf((char *)info.id.name, sizeof(info.id.name), "%s", name);
	if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &info) < 0) {
		close(fd);
		return -1;
	}
	if (max_out)
		*max_out = (int)info.value.integer.max;

	memset(&ev, 0, sizeof(ev));
	ev.id = info.id;
	if (!write) {
		if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_READ, &ev) < 0) {
			close(fd);
			return -1;
		}
		if (val)
			*val = (int)ev.value.integer.value[0];
	} else {
		int v = *val;
		if (v < (int)info.value.integer.min)
			v = (int)info.value.integer.min;
		if (v > (int)info.value.integer.max)
			v = (int)info.value.integer.max;
		for (i = 0; i < (int)info.count && i < 128; i++)
			ev.value.integer.value[i] = v;
		if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &ev) < 0) {
			close(fd);
			return -1;
		}
		*val = v;
	}
	close(fd);
	return 0;
}

static int cmp_svc(const void *a, const void *b)
{
	const struct svc_entry *sa = a, *sb = b;

	return strcmp(sa->name, sb->name);
}

void sys_init(struct sys_state *s)
{
	struct stat st;
	char p[160];

	memset(s, 0, sizeof(*s));
	s->bl_pct = 50;
	s->dac_vol = 179;
	s->dac_max = 255;
	s->mic1_gain = 10;
	s->mic1_max = 14;
	s->mic2_gain = 10;
	s->mic2_max = 14;
	s->sleep1_sec = 0;
	s->sleep2_sec = 0;
	s->sleep_on_usb = 0;
	s->wake_rtc_min = 0;
	snprintf(s->tz, sizeof(s->tz), "UTC");
	snprintf(s->x11_user, sizeof(s->x11_user), "user");

	mkpath(p, sizeof(p), "/etc/flash/init.d");
	if (stat(p, &st) == 0 && S_ISDIR(st.st_mode)) {
		s->in_chroot = 1;
		mkpath(s->etc_dir, sizeof(s->etc_dir), "/etc/flash");
	} else {
		s->in_chroot = 0;
		mkpath(s->etc_dir, sizeof(s->etc_dir), "/etc");
	}
	sys_refresh(s);
}

void sys_refresh(struct sys_state *s)
{
	char p[256], buf[128];
	struct stat st;
	struct statvfs sv;
	FILE *f;
	DIR *d;
	struct dirent *de;

	/* Display backlight */
	mkpath(p, sizeof(p), "/sys/class/backlight/backlight/max_brightness");
	if (read_int_file(p, &s->bl_max) == 0 && s->bl_max > 0) {
		mkpath(p, sizeof(p), "/sys/class/backlight/backlight/brightness");
		if (read_int_file(p, &s->bl_cur) == 0) {
			s->bl_avail = 1;
			s->bl_pct = (s->bl_cur * 100 + s->bl_max / 2) / s->bl_max;
		}
	} else {
		s->bl_avail = 0;
	}

	/* X11 autostart & user */
	snprintf(p, sizeof(p), "%s/runlevels/x11/x11", s->etc_dir);
	s->x11_autostart = (lstat(p, &st) == 0);
	snprintf(p, sizeof(p), "%s/conf.d/x11", s->etc_dir);
	if (read_kv(p, "X_USER", buf, sizeof(buf)) == 0 && buf[0])
		snprintf(s->x11_user, sizeof(s->x11_user), "%.*s",
			 (int)sizeof(s->x11_user) - 1, buf);
	else
		snprintf(s->x11_user, sizeof(s->x11_user), "user");

	/* Saved CoreP4X sleep & boot defaults */
	snprintf(p, sizeof(p), "%s/conf.d/corep4x", s->etc_dir);
	if (read_kv(p, "SLEEP1_SEC", buf, sizeof(buf)) == 0)
		s->sleep1_sec = atoi(buf);
	if (read_kv(p, "SLEEP2_SEC", buf, sizeof(buf)) == 0)
		s->sleep2_sec = atoi(buf);
	if (read_kv(p, "SLEEP_ON_USB", buf, sizeof(buf)) == 0)
		s->sleep_on_usb = atoi(buf) ? 1 : 0;
	if (read_kv(p, "WAKE_RTC_MIN", buf, sizeof(buf)) == 0)
		s->wake_rtc_min = atoi(buf);

	/* Audio (direct ALSA ioctl) */
	if (alsa_ctl_rw("DAC Playback Volume", 0, &s->dac_vol, &s->dac_max) == 0) {
		s->audio_avail = 1;
		alsa_ctl_rw("ADC MIC1 Capture Volume", 0, &s->mic1_gain, &s->mic1_max);
		alsa_ctl_rw("ADC MIC2 Capture Volume", 0, &s->mic2_gain, &s->mic2_max);
	} else {
		s->audio_avail = 0;
	}

	/* Hostname & TZ */
	snprintf(p, sizeof(p), "%s/hostname", s->etc_dir);
	if (read_str_file(p, s->hostname, sizeof(s->hostname)) != 0 || !s->hostname[0]) {
		if (gethostname(s->hostname, sizeof(s->hostname) - 1) != 0)
			snprintf(s->hostname, sizeof(s->hostname), "corep4x");
		s->hostname[sizeof(s->hostname) - 1] = '\0';
	}
	snprintf(p, sizeof(p), "%s/TZ", s->etc_dir);
	if (read_str_file(p, s->tz, sizeof(s->tz)) != 0 || !s->tz[0])
		snprintf(s->tz, sizeof(s->tz), "UTC");

	/* RTC */
	mkpath(p, sizeof(p), "/dev/rtc0");
	s->rtc_avail = (stat(p, &st) == 0);

	/* Memory & Uptime */
	mkpath(p, sizeof(p), "/proc/meminfo");
	f = fopen(p, "r");
	if (f) {
		char line[128];
		long v;

		s->mem_total_kb = 0;
		s->mem_avail_kb = 0;
		while (fgets(line, sizeof(line), f)) {
			if (sscanf(line, "MemTotal: %ld kB", &v) == 1)
				s->mem_total_kb = v;
			else if (sscanf(line, "MemAvailable: %ld kB", &v) == 1)
				s->mem_avail_kb = v;
			else if (!s->mem_avail_kb && sscanf(line, "MemFree: %ld kB", &v) == 1)
				s->mem_avail_kb = v;
		}
		fclose(f);
	}
	mkpath(p, sizeof(p), "/proc/uptime");
	f = fopen(p, "r");
	if (f) {
		double up = 0;
		if (fscanf(f, "%lf", &up) == 1)
			s->uptime_sec = (long)up;
		fclose(f);
	}

	/* Flash & /data */
	mkpath(p, sizeof(p), "/flash");
	if (statvfs(p, &sv) == 0)
		s->flash_free_kb = (long)((unsigned long long)sv.f_bavail * sv.f_frsize / 1024ULL);
	else
		s->flash_free_kb = -1;

	mkpath(p, sizeof(p), "/data");
	s->data_mounted = (stat(p, &st) == 0 && S_ISDIR(st.st_mode));

	/* Dynamic Services enumeration */
	s->nsvcs = 0;
	snprintf(p, sizeof(p), "%s/init.d", s->etc_dir);
	d = opendir(p);
	if (d) {
		while ((de = readdir(d)) != NULL && s->nsvcs < SYS_MAX_SVCS) {
			struct svc_entry *e;
			char sp[256];

			if (de->d_name[0] == '.' || !strcmp(de->d_name, "functions.sh") ||
			    !strcmp(de->d_name, "rcS") || !strcmp(de->d_name, "rcK") ||
			    !strcmp(de->d_name, "hostname") || !strcmp(de->d_name, "corep4x") ||
			    !strcmp(de->d_name, "killprocs"))
				continue;
			e = &s->svcs[s->nsvcs++];
			memset(e, 0, sizeof(*e));
			snprintf(e->name, sizeof(e->name), "%.*s",
				 (int)sizeof(e->name) - 1, de->d_name);
			snprintf(e->runlevel, sizeof(e->runlevel), "%s",
				 !strcmp(e->name, "x11") ? "x11" : "default");

			snprintf(sp, sizeof(sp), "%s/runlevels/%s/%s",
				 s->etc_dir, e->runlevel, e->name);
			e->enabled = (lstat(sp, &st) == 0);

			mkpath(sp, sizeof(sp), "/run/openrc/started/");
			strncat(sp, e->name, sizeof(sp) - strlen(sp) - 1);
			e->running = (lstat(sp, &st) == 0);
		}
		closedir(d);
		qsort(s->svcs, (size_t)s->nsvcs, sizeof(s->svcs[0]), cmp_svc);
	}

	/* Bluetooth (hci0 via direct HCIGETDEVINFO) */
	s->bt_avail = 0;
	s->bt_up = 0;
	s->bt_addr[0] = '\0';
	if (!cfg_root()[0]) {
		int bfd = socket(31 /* AF_BLUETOOTH */, SOCK_RAW | SOCK_CLOEXEC, 1 /* HCI */);
		if (bfd >= 0) {
			struct {
				uint16_t dev_id;
				char name[8];
				uint8_t bdaddr[6];
				uint32_t flags;
				uint8_t pad[72];
			} di;
			memset(&di, 0, sizeof(di));
			di.dev_id = 0;
			if (ioctl(bfd, _IOR('H', 211, int), &di) == 0) {
				s->bt_avail = 1;
				s->bt_up = (di.flags & 1) ? 1 : 0;
				snprintf(s->bt_addr, sizeof(s->bt_addr),
					 "%02X:%02X:%02X:%02X:%02X:%02X",
					 di.bdaddr[5], di.bdaddr[4], di.bdaddr[3],
					 di.bdaddr[2], di.bdaddr[1], di.bdaddr[0]);
			}
			close(bfd);
		}
	} else {
		/* Host unit test mock */
		s->bt_avail = 1;
		s->bt_up = 1;
		snprintf(s->bt_addr, sizeof(s->bt_addr), "02:00:00:00:00:01");
	}

	/* CPU frequency scaling */
	s->cpu_freq_avail = 0;
	s->cpu_cur_mhz = 400;
	snprintf(s->cpu_gov, sizeof(s->cpu_gov), "ondemand");
	mkpath(p, sizeof(p), "/sys/devices/system/cpu/cpufreq/policy0/scaling_governor");
	if (read_str_file(p, s->cpu_gov, sizeof(s->cpu_gov)) == 0 && s->cpu_gov[0]) {
		int khz = 0;
		s->cpu_freq_avail = 1;
		mkpath(p, sizeof(p), "/sys/devices/system/cpu/cpufreq/policy0/scaling_cur_freq");
		if (read_int_file(p, &khz) == 0 && khz > 0)
			s->cpu_cur_mhz = khz / 1000;
	}

	/* M5PM1 PMIC telemetry (scan *-006e across I2C buses) */
	s->pmic_avail = 0;
	mkpath(p, sizeof(p), "/sys/bus/i2c/devices");
	d = opendir(p);
	if (d) {
		while ((de = readdir(d)) != NULL) {
			size_t dl = strlen(de->d_name);
			char sp[320];

			if (dl < 5 || strcmp(de->d_name + dl - 5, "-006e") != 0)
				continue;
			snprintf(sp, sizeof(sp), "%s/%s/pwr_src", p, de->d_name);
			if (read_int_file(sp, &s->pwr_src) == 0) {
				s->pmic_avail = 1;
				snprintf(sp, sizeof(sp), "%s/%s/vbat_mv", p, de->d_name);
				read_int_file(sp, &s->vbat_mv);
				snprintf(sp, sizeof(sp), "%s/%s/vin_mv", p, de->d_name);
				read_int_file(sp, &s->vin_mv);
				snprintf(sp, sizeof(sp), "%s/%s/v5inout_mv", p, de->d_name);
				read_int_file(sp, &s->v5inout_mv);
				break;
			}
		}
		closedir(d);
	}
}

/* ---- Mutators ---- */

int sys_bt_set_power(struct sys_state *s, int on)
{
	if (run_helper(s, "bt-power", on ? "on" : "off", NULL, NULL) == 0) {
		s->bt_up = on ? 1 : 0;
		if (!s->bt_up)
			s->nbt_devs = 0;
		snprintf(s->status, sizeof(s->status), "Bluetooth: %s", on ? "ON" : "OFF");
		return 0;
	}
	return -1;
}

int sys_bt_scan(struct sys_state *s)
{
	const char *helper = getenv("COREP4X_CFG_HELPER");
	int pfd[2];
	pid_t pid;
	FILE *f;
	char line[128];
	int st = 0;

	if (!helper || !helper[0])
		helper = "/usr/libexec/corep4x-cfg-helper";
	if (pipe(pfd) < 0) {
		snprintf(s->status, sizeof(s->status), "pipe failed");
		return -1;
	}
	pid = fork();
	if (pid < 0) {
		close(pfd[0]);
		close(pfd[1]);
		snprintf(s->status, sizeof(s->status), "fork failed");
		return -1;
	}
	if (pid == 0) {
		close(pfd[0]);
		dup2(pfd[1], STDOUT_FILENO);
		close(pfd[1]);
		execl(helper, helper, "bt-scan", (char *)NULL);
		_exit(127);
	}
	close(pfd[1]);
	s->nbt_devs = 0;
	f = fdopen(pfd[0], "r");
	if (f) {
		while (fgets(line, sizeof(line), f) && s->nbt_devs < SYS_MAX_BT) {
			char *t1, *t2, *t3, *nl;
			struct bt_dev *d;

			nl = strchr(line, '\n');
			if (nl) *nl = '\0';
			t1 = strchr(line, '\t');
			if (!t1) continue;
			*t1++ = '\0';
			t2 = strchr(t1, '\t');
			if (!t2) continue;
			*t2++ = '\0';
			t3 = strchr(t2, '\t');
			if (!t3) continue;
			*t3++ = '\0';
			d = &s->bt_devs[s->nbt_devs++];
			memset(d, 0, sizeof(*d));
			snprintf(d->addr, sizeof(d->addr), "%.*s",
				 (int)sizeof(d->addr) - 1, line);
			d->rssi = atoi(t1);
			d->addr_type = atoi(t2);
			snprintf(d->name, sizeof(d->name), "%.*s",
				 (int)sizeof(d->name) - 1, t3);
		}
		fclose(f);
	} else {
		close(pfd[0]);
	}
	if (waitpid(pid, &st, 0) < 0 || !WIFEXITED(st) || WEXITSTATUS(st) != 0) {
		snprintf(s->status, sizeof(s->status), "BLE scan failed");
		return -1;
	}
	s->bt_avail = 1;
	s->bt_up = 1;
	snprintf(s->status, sizeof(s->status), "Found %d BLE device(s)", s->nbt_devs);
	return 0;
}

int sys_set_backlight_pct(struct sys_state *s, int pct)
{
	char p[256], vbuf[32];
	int raw;

	if (!s->bl_avail || s->bl_max <= 0)
		return -1;
	if (pct < 5)
		pct = 5;
	if (pct > 100)
		pct = 100;
	raw = (s->bl_max * pct + 50) / 100;
	if (raw < 1)
		raw = 1;
	if (raw > s->bl_max)
		raw = s->bl_max;
	mkpath(p, sizeof(p), "/sys/class/backlight/backlight/brightness");
	snprintf(vbuf, sizeof(vbuf), "%d\n", raw);
	if (write_str_file(p, vbuf) == 0) {
		s->bl_cur = raw;
		s->bl_pct = pct;
		snprintf(s->status, sizeof(s->status), "Backlight: %d%%", pct);
		return 0;
	}
	snprintf(vbuf, sizeof(vbuf), "%d", raw);
	if (run_helper(s, "set-backlight", vbuf, NULL, NULL) == 0) {
		s->bl_cur = raw;
		s->bl_pct = pct;
		snprintf(s->status, sizeof(s->status), "Backlight: %d%%", pct);
		return 0;
	}
	snprintf(s->status, sizeof(s->status), "Cannot write backlight");
	return -1;
}

int sys_set_x11_autostart(struct sys_state *s, int on)
{
	if (run_helper(s, "svc-boot", "x11", on ? "on" : "off", NULL) == 0) {
		s->x11_autostart = on ? 1 : 0;
		snprintf(s->status, sizeof(s->status), "X11 boot: %s", on ? "ON" : "OFF");
		return 0;
	}
	return -1;
}

int sys_toggle_x11_user(struct sys_state *s)
{
	const char *next = !strcmp(s->x11_user, "root") ? "user" : "root";

	if (run_helper(s, "set-conf", "x11", "X_USER", next) == 0) {
		snprintf(s->x11_user, sizeof(s->x11_user), "%s", next);
		snprintf(s->status, sizeof(s->status), "X11 user: %s (next start)", next);
		return 0;
	}
	return -1;
}

int sys_save_display_defaults(struct sys_state *s)
{
	char v[16];

	snprintf(v, sizeof(v), "%d", s->bl_pct);
	if (run_helper(s, "set-conf", "corep4x", "BACKLIGHT_PCT", v) == 0) {
		snprintf(s->status, sizeof(s->status), "Saved backlight default (%d%%)", s->bl_pct);
		return 0;
	}
	return -1;
}

int sys_set_dac_vol(struct sys_state *s, int val)
{
	char v[16];

	if (!s->audio_avail)
		return -1;
	if (val < 0)
		val = 0;
	if (val > s->dac_max)
		val = s->dac_max;
	if (alsa_ctl_rw("DAC Playback Volume", 1, &val, &s->dac_max) == 0) {
		s->dac_vol = val;
		snprintf(s->status, sizeof(s->status), "Speaker: %d/%d", val, s->dac_max);
		return 0;
	}
	snprintf(v, sizeof(v), "%d", val);
	if (run_helper(s, "set-audio", "dac", v, NULL) == 0) {
		s->dac_vol = val;
		snprintf(s->status, sizeof(s->status), "Speaker: %d/%d", val, s->dac_max);
		return 0;
	}
	snprintf(s->status, sizeof(s->status), "Cannot set speaker volume");
	return -1;
}

int sys_set_mic1_gain(struct sys_state *s, int val)
{
	char v[16];

	if (!s->audio_avail)
		return -1;
	if (val < 0)
		val = 0;
	if (val > s->mic1_max)
		val = s->mic1_max;
	if (alsa_ctl_rw("ADC MIC1 Capture Volume", 1, &val, &s->mic1_max) == 0) {
		s->mic1_gain = val;
		snprintf(s->status, sizeof(s->status), "MIC1 gain: %d/%d", val, s->mic1_max);
		return 0;
	}
	snprintf(v, sizeof(v), "%d", val);
	if (run_helper(s, "set-audio", "mic1", v, NULL) == 0) {
		s->mic1_gain = val;
		snprintf(s->status, sizeof(s->status), "MIC1 gain: %d/%d", val, s->mic1_max);
		return 0;
	}
	return -1;
}

int sys_set_mic2_gain(struct sys_state *s, int val)
{
	char v[16];

	if (!s->audio_avail)
		return -1;
	if (val < 0)
		val = 0;
	if (val > s->mic2_max)
		val = s->mic2_max;
	if (alsa_ctl_rw("ADC MIC2 Capture Volume", 1, &val, &s->mic2_max) == 0) {
		s->mic2_gain = val;
		snprintf(s->status, sizeof(s->status), "MIC2 gain: %d/%d", val, s->mic2_max);
		return 0;
	}
	snprintf(v, sizeof(v), "%d", val);
	if (run_helper(s, "set-audio", "mic2", v, NULL) == 0) {
		s->mic2_gain = val;
		snprintf(s->status, sizeof(s->status), "MIC2 gain: %d/%d", val, s->mic2_max);
		return 0;
	}
	return -1;
}

int sys_save_audio_defaults(struct sys_state *s)
{
	char v1[16], v2[16], v3[16];

	snprintf(v1, sizeof(v1), "%d", s->dac_vol);
	snprintf(v2, sizeof(v2), "%d", s->mic1_gain);
	snprintf(v3, sizeof(v3), "%d", s->mic2_gain);
	if (run_helper(s, "set-conf", "corep4x", "DAC_VOLUME", v1) == 0 &&
	    run_helper(s, "set-conf", "corep4x", "MIC1_GAIN", v2) == 0 &&
	    run_helper(s, "set-conf", "corep4x", "MIC2_GAIN", v3) == 0) {
		snprintf(s->status, sizeof(s->status), "Saved audio defaults");
		return 0;
	}
	return -1;
}

int sys_set_hostname(struct sys_state *s, const char *name)
{
	if (!name || !name[0]) {
		snprintf(s->status, sizeof(s->status), "Hostname cannot be empty");
		return -1;
	}
	if (run_helper(s, "set-hostname", name, NULL, NULL) == 0) {
		snprintf(s->hostname, sizeof(s->hostname), "%s", name);
		snprintf(s->status, sizeof(s->status), "Hostname set to %s", name);
		return 0;
	}
	return -1;
}

int sys_set_utc_time(struct sys_state *s, const char *ymdhms)
{
	struct tm tm;
	int y, mo, d, h, mi, sec = 0;
	time_t epoch;
	char ebuf[32];

	if (!ymdhms || sscanf(ymdhms, "%d-%d-%d %d:%d:%d", &y, &mo, &d, &h, &mi, &sec) < 5) {
		snprintf(s->status, sizeof(s->status), "Format: YYYY-MM-DD HH:MM");
		return -1;
	}
	if (y < 2020 || y > 2099 || mo < 1 || mo > 12 || d < 1 || d > 31 ||
	    h < 0 || h > 23 || mi < 0 || mi > 59 || sec < 0 || sec > 59) {
		snprintf(s->status, sizeof(s->status), "Invalid date/time");
		return -1;
	}
	memset(&tm, 0, sizeof(tm));
	tm.tm_year = y - 1900;
	tm.tm_mon = mo - 1;
	tm.tm_mday = d;
	tm.tm_hour = h;
	tm.tm_min = mi;
	tm.tm_sec = sec;
	epoch = timegm(&tm);
	if (epoch < 0) {
		snprintf(s->status, sizeof(s->status), "Time conversion failed");
		return -1;
	}
	snprintf(ebuf, sizeof(ebuf), "%lld", (long long)epoch);
	if (run_helper(s, "set-time", ebuf, NULL, NULL) == 0) {
		snprintf(s->status, sizeof(s->status), "Clock & RTC updated");
		return 0;
	}
	return -1;
}

int sys_cycle_tz(struct sys_state *s, int dir)
{
	int i, cur = 0, next;

	for (i = 0; i < LEN(tz_presets); i++) {
		if (!strcmp(s->tz, tz_presets[i])) {
			cur = i;
			break;
		}
	}
	next = (cur + (dir >= 0 ? 1 : LEN(tz_presets) - 1)) % LEN(tz_presets);
	if (run_helper(s, "set-tz", tz_presets[next], NULL, NULL) == 0) {
		snprintf(s->tz, sizeof(s->tz), "%s", tz_presets[next]);
		setenv("TZ", s->tz, 1);
		tzset();
		snprintf(s->status, sizeof(s->status), "Timezone: %s", s->tz);
		return 0;
	}
	return -1;
}

int sys_svc_toggle_boot(struct sys_state *s, int idx)
{
	struct svc_entry *e;
	int on;

	if (idx < 0 || idx >= s->nsvcs)
		return -1;
	e = &s->svcs[idx];
	on = !e->enabled;
	if (run_helper(s, "svc-boot", e->name, on ? "on" : "off", NULL) == 0) {
		e->enabled = on;
		snprintf(s->status, sizeof(s->status), "%s boot: %s", e->name, on ? "ON" : "OFF");
		return 0;
	}
	return -1;
}

int sys_svc_toggle_run(struct sys_state *s, int idx)
{
	struct svc_entry *e;
	const char *act;

	if (idx < 0 || idx >= s->nsvcs)
		return -1;
	if (s->in_chroot) {
		snprintf(s->status, sizeof(s->status), "Use console for live start/stop");
		return -1;
	}
	e = &s->svcs[idx];
	act = e->running ? "stop" : "start";
	if (run_helper(s, "svc-action", e->name, act, NULL) == 0) {
		e->running = !e->running;
		snprintf(s->status, sizeof(s->status), "%s %sed", e->name, act);
		return 0;
	}
	return -1;
}

static int cycle_int(const int *arr, int n, int cur, int dir)
{
	int i, idx = 0;

	for (i = 0; i < n; i++) {
		if (arr[i] == cur) {
			idx = i;
			break;
		}
	}
	return arr[(idx + (dir >= 0 ? 1 : n - 1)) % n];
}

int sys_cycle_cpu_gov(struct sys_state *s, int dir)
{
	int i, cur = 0, next;

	for (i = 0; i < LEN(cpu_gov_presets); i++) {
		if (!strcmp(s->cpu_gov, cpu_gov_presets[i])) {
			cur = i;
			break;
		}
	}
	next = (cur + (dir >= 0 ? 1 : LEN(cpu_gov_presets) - 1)) % LEN(cpu_gov_presets);
	if (run_helper(s, "set-cpugov", cpu_gov_presets[next], NULL, NULL) == 0) {
		snprintf(s->cpu_gov, sizeof(s->cpu_gov), "%s", cpu_gov_presets[next]);
		sys_refresh(s);
		snprintf(s->status, sizeof(s->status), "CPU Governor: %s (%d MHz)",
			 s->cpu_gov, s->cpu_cur_mhz);
		return 0;
	}
	return -1;
}

int sys_cycle_sleep1(struct sys_state *s, int dir)
{
	int next = cycle_int(sleep1_presets, LEN(sleep1_presets), s->sleep1_sec, dir);
	char v[16], d[24];

	snprintf(v, sizeof(v), "%d", next);
	if (run_helper(s, "set-conf", "corep4x", "SLEEP1_SEC", v) == 0) {
		s->sleep1_sec = next;
		sys_fmt_duration(next, d, sizeof(d));
		snprintf(s->status, sizeof(s->status), "Light Sleep: %s", d);
		return 0;
	}
	return -1;
}

int sys_cycle_sleep2(struct sys_state *s, int dir)
{
	int next = cycle_int(sleep2_presets, LEN(sleep2_presets), s->sleep2_sec, dir);
	char v[16], d[24];

	snprintf(v, sizeof(v), "%d", next);
	if (run_helper(s, "set-conf", "corep4x", "SLEEP2_SEC", v) == 0) {
		s->sleep2_sec = next;
		sys_fmt_duration(next, d, sizeof(d));
		snprintf(s->status, sizeof(s->status), "Deep Sleep: %s", d);
		return 0;
	}
	return -1;
}

int sys_toggle_sleep_on_usb(struct sys_state *s)
{
	int next = !s->sleep_on_usb;

	if (run_helper(s, "set-conf", "corep4x", "SLEEP_ON_USB", next ? "1" : "0") == 0) {
		s->sleep_on_usb = next;
		snprintf(s->status, sizeof(s->status), "Sleep on USB: %s",
			 next ? "Allow" : "Keep Awake");
		return 0;
	}
	return -1;
}

int sys_cycle_wake_rtc(struct sys_state *s, int dir)
{
	int next = cycle_int(wake_rtc_presets, LEN(wake_rtc_presets), s->wake_rtc_min, dir);
	char v[16];

	snprintf(v, sizeof(v), "%d", next);
	if (run_helper(s, "set-conf", "corep4x", "WAKE_RTC_MIN", v) == 0) {
		s->wake_rtc_min = next;
		if (next > 0)
			snprintf(s->status, sizeof(s->status), "RTC Wake Timer: %dm", next);
		else
			snprintf(s->status, sizeof(s->status), "RTC Wake Timer: Off");
		return 0;
	}
	return -1;
}

int sys_trigger_sleep1(struct sys_state *s)
{
	if (run_helper(s, "sleep1", NULL, NULL, NULL) == 0) {
		snprintf(s->status, sizeof(s->status), "Entering Light Sleep...");
		return 0;
	}
	return -1;
}

int sys_trigger_power(struct sys_state *s, const char *action)
{
	if (run_helper(s, "power", action, NULL, NULL) == 0) {
		snprintf(s->status, sizeof(s->status), "Power: %s...", action);
		return 0;
	}
	return -1;
}

const char *sys_pwr_src_name(int src)
{
	switch (src) {
	case 0: return "5VIN (USB)";
	case 1: return "5VINOUT";
	case 2: return "Battery";
	default: return "Unknown";
	}
}

void sys_fmt_duration(int sec, char *buf, size_t n)
{
	if (sec <= 0)
		snprintf(buf, n, "Off");
	else if (sec < 60)
		snprintf(buf, n, "%ds", sec);
	else if (sec % 60 == 0)
		snprintf(buf, n, "%dm", sec / 60);
	else
		snprintf(buf, n, "%dm%ds", sec / 60, sec % 60);
}
