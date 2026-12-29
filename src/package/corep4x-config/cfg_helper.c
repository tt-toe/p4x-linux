// SPDX-License-Identifier: GPL-2.0-only
/*
 * corep4x-cfg-helper - narrow, strictly validated setuid-root helper for
 * privileged CoreP4X settings (0 KB idle RAM, works from both flash and X11 chroot).
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/rtc.h>
#include <poll.h>
#include <signal.h>
#include <sound/asound.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static const char *cfg_root(void)
{
	/* Only allow root override when not running setuid (host unit tests). */
	if (getuid() == geteuid()) {
		const char *r = getenv("COREP4X_CFG_ROOT");
		if (r && r[0])
			return r;
	}
	return "";
}

static void get_etc_dir(char *out, size_t n)
{
	struct stat st;
	char p[160];

	snprintf(p, sizeof(p), "%s/etc/flash/init.d", cfg_root());
	if (stat(p, &st) == 0 && S_ISDIR(st.st_mode))
		snprintf(out, n, "%s/etc/flash", cfg_root());
	else
		snprintf(out, n, "%s/etc", cfg_root());
}

static int valid_ident(const char *s, int allow_dash, size_t max_len)
{
	size_t i, l;

	if (!s || !s[0])
		return 0;
	l = strlen(s);
	if (l > max_len)
		return 0;
	for (i = 0; i < l; i++) {
		unsigned char c = (unsigned char)s[i];
		if (isalnum(c) || c == '_' || (allow_dash && c == '-'))
			continue;
		return 0;
	}
	return 1;
}

static int valid_tz(const char *s)
{
	size_t i, l;

	if (!s || !s[0])
		return 0;
	l = strlen(s);
	if (l > 40)
		return 0;
	for (i = 0; i < l; i++) {
		unsigned char c = (unsigned char)s[i];
		if (isalnum(c) || c == '+' || c == '-' || c == ':' || c == ',' || c == '/' || c == '_')
			continue;
		return 0;
	}
	return 1;
}

static int valid_uint(const char *s, int minv, int maxv)
{
	char *end = NULL;
	long v;

	if (!s || !s[0])
		return 0;
	v = strtol(s, &end, 10);
	if (!end || *end != '\0')
		return 0;
	return v >= minv && v <= maxv;
}

static int signal_sleepd(int sig)
{
	char p[160];
	FILE *f;
	long pid = 0;
	int rc = -1;

	snprintf(p, sizeof(p), "%s/run/sleepd.pid", cfg_root());
	f = fopen(p, "r");
	if (!f)
		return -1;
	if (fscanf(f, "%ld", &pid) == 1 && pid > 1)
		rc = kill((pid_t)pid, sig);
	fclose(f);
	return rc;
}

static int update_kv_file(const char *path, const char *key, const char *val)
{
	char tmp[280], line[256];
	FILE *in, *out;
	size_t klen = strlen(key);
	int found = 0;

	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	out = fopen(tmp, "w");
	if (!out)
		return 1;

	in = fopen(path, "r");
	if (in) {
		while (fgets(line, sizeof(line), in)) {
			if (!strncmp(line, key, klen) && line[klen] == '=') {
				fprintf(out, "%s=%s\n", key, val);
				found = 1;
			} else {
				fputs(line, out);
			}
		}
		fclose(in);
	}
	if (!found)
		fprintf(out, "%s=%s\n", key, val);
	if (fclose(out) != 0)
		return 1;
	chmod(tmp, 0644);
	return rename(tmp, path) == 0 ? 0 : 1;
}

static int cmd_set_hostname(const char *name)
{
	char etc[160], p[200];
	FILE *f;

	if (!valid_ident(name, 1, 63))
		return 1;
	get_etc_dir(etc, sizeof(etc));
	snprintf(p, sizeof(p), "%s/hostname", etc);
	f = fopen(p, "w");
	if (!f)
		return 1;
	fprintf(f, "%s\n", name);
	if (fclose(f) != 0)
		return 1;
	if (!cfg_root()[0])
		sethostname(name, strlen(name));
	return 0;
}

static int cmd_set_tz(const char *tz)
{
	char etc[160], p[200];
	FILE *f;

	if (!valid_tz(tz))
		return 1;
	get_etc_dir(etc, sizeof(etc));
	snprintf(p, sizeof(p), "%s/TZ", etc);
	f = fopen(p, "w");
	if (!f)
		return 1;
	fprintf(f, "%s\n", tz);
	return fclose(f) == 0 ? 0 : 1;
}

static int set_rtc_from_epoch(time_t epoch, int is_alarm)
{
	struct tm tm;
	struct rtc_time rt;
	struct rtc_wkalrm alm;
	int fd, rc;

	if (!gmtime_r(&epoch, &tm))
		return -1;
	memset(&rt, 0, sizeof(rt));
	rt.tm_sec = tm.tm_sec;
	rt.tm_min = tm.tm_min;
	rt.tm_hour = tm.tm_hour;
	rt.tm_mday = tm.tm_mday;
	rt.tm_mon = tm.tm_mon;
	rt.tm_year = tm.tm_year;
	rt.tm_wday = tm.tm_wday;
	rt.tm_yday = tm.tm_yday;

	fd = open("/dev/rtc0", O_RDWR | O_CLOEXEC);
	if (fd < 0)
		return -1;
	if (!is_alarm) {
		rc = ioctl(fd, RTC_SET_TIME, &rt);
	} else {
		memset(&alm, 0, sizeof(alm));
		alm.enabled = 1;
		alm.time = rt;
		rc = ioctl(fd, RTC_WKALM_SET, &alm);
	}
	close(fd);
	return rc;
}

static int cmd_set_time(const char *epoch_str)
{
	char *end = NULL;
	long long ep;
	struct timespec ts;

	if (!epoch_str || !epoch_str[0])
		return 1;
	ep = strtoll(epoch_str, &end, 10);
	if (!end || *end != '\0' || ep < 1577836800LL || ep > 4102444800LL)
		return 1;
	if (cfg_root()[0])
		return 0; /* dry-run in unit test */

	ts.tv_sec = (time_t)ep;
	ts.tv_nsec = 0;
	if (clock_settime(CLOCK_REALTIME, &ts) < 0)
		return 1;
	set_rtc_from_epoch((time_t)ep, 0);
	return 0;
}

static int cmd_set_conf(const char *file, const char *key, const char *val)
{
	char etc[160], dir[200], p[240];
	int notify_sleepd = 0;

	if (!strcmp(file, "x11")) {
		if (strcmp(key, "X_USER") != 0)
			return 1;
		if (strcmp(val, "user") != 0 && strcmp(val, "root") != 0)
			return 1;
	} else if (!strcmp(file, "corep4x")) {
		if (!strcmp(key, "BACKLIGHT_PCT")) {
			if (!valid_uint(val, 5, 100))
				return 1;
		} else if (!strcmp(key, "DAC_VOLUME")) {
			if (!valid_uint(val, 0, 255))
				return 1;
		} else if (!strcmp(key, "MIC1_GAIN") || !strcmp(key, "MIC2_GAIN")) {
			if (!valid_uint(val, 0, 14))
				return 1;
		} else if (!strcmp(key, "SLEEP1_SEC") || !strcmp(key, "SLEEP2_SEC")) {
			if (!valid_uint(val, 0, 86400))
				return 1;
			notify_sleepd = 1;
		} else if (!strcmp(key, "SLEEP_ON_USB")) {
			if (!valid_uint(val, 0, 1))
				return 1;
			notify_sleepd = 1;
		} else if (!strcmp(key, "WAKE_RTC_MIN")) {
			if (!valid_uint(val, 0, 1440))
				return 1;
			notify_sleepd = 1;
		} else {
			return 1;
		}
	} else {
		return 1;
	}

	get_etc_dir(etc, sizeof(etc));
	snprintf(dir, sizeof(dir), "%s/conf.d", etc);
	mkdir(dir, 0755);
	snprintf(p, sizeof(p), "%s/%s", dir, file);
	if (update_kv_file(p, key, val) != 0)
		return 1;
	if (notify_sleepd)
		signal_sleepd(SIGHUP);
	return 0;
}

static int cmd_svc_boot(const char *svc, const char *onoff)
{
	char etc[160], initp[220], rldir[220], linkp[240], target[96];
	const char *rl;
	struct stat st;

	if (!valid_ident(svc, 1, 31))
		return 1;
	get_etc_dir(etc, sizeof(etc));
	snprintf(initp, sizeof(initp), "%s/init.d/%s", etc, svc);
	if (stat(initp, &st) != 0)
		return 1;

	rl = !strcmp(svc, "x11") ? "x11" : "default";
	snprintf(rldir, sizeof(rldir), "%s/runlevels/%s", etc, rl);
	mkdir(rldir, 0755);
	snprintf(linkp, sizeof(linkp), "%s/%s", rldir, svc);

	if (!strcmp(onoff, "on")) {
		snprintf(target, sizeof(target), "/etc/init.d/%s", svc);
		unlink(linkp);
		return symlink(target, linkp) == 0 ? 0 : 1;
	} else if (!strcmp(onoff, "off")) {
		if (unlink(linkp) != 0 && errno != ENOENT)
			return 1;
		return 0;
	}
	return 1;
}

static int cmd_svc_action(const char *svc, const char *act)
{
	char *argv[4];

	if (!valid_ident(svc, 1, 31))
		return 1;
	if (strcmp(act, "start") != 0 && strcmp(act, "stop") != 0)
		return 1;
	if (cfg_root()[0])
		return 0;
	if (access("/sbin/rc-service", X_OK) != 0)
		return 1;
	argv[0] = (char *)"/sbin/rc-service";
	argv[1] = (char *)svc;
	argv[2] = (char *)act;
	argv[3] = NULL;
	execv("/sbin/rc-service", argv);
	return 1;
}

static int read_wake_rtc_min(void)
{
	char etc[160], p[200], line[128];
	FILE *f;
	int v = 0;

	get_etc_dir(etc, sizeof(etc));
	snprintf(p, sizeof(p), "%s/conf.d/corep4x", etc);
	f = fopen(p, "r");
	if (!f)
		return 0;
	while (fgets(line, sizeof(line), f)) {
		if (!strncmp(line, "WAKE_RTC_MIN=", 13))
			v = atoi(line + 13);
	}
	fclose(f);
	return v > 0 ? v : 0;
}

static int alsa_set_ctl(const char *name, int val)
{
	struct snd_ctl_elem_info info;
	struct snd_ctl_elem_value ev;
	int fd, i;

	fd = open("/dev/snd/controlC0", O_RDWR | O_CLOEXEC);
	if (fd < 0)
		return -1;
	memset(&info, 0, sizeof(info));
	info.id.iface = SNDRV_CTL_ELEM_IFACE_MIXER;
	snprintf((char *)info.id.name, sizeof(info.id.name), "%s", name);
	if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &info) < 0) {
		close(fd);
		return -1;
	}
	if (val < (int)info.value.integer.min)
		val = (int)info.value.integer.min;
	if (val > (int)info.value.integer.max)
		val = (int)info.value.integer.max;
	memset(&ev, 0, sizeof(ev));
	ev.id = info.id;
	for (i = 0; i < (int)info.count && i < 128; i++)
		ev.value.integer.value[i] = val;
	i = ioctl(fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &ev);
	close(fd);
	return i < 0 ? -1 : 0;
}

static int cmd_init_audio(const char *dac_s, const char *m1_s, const char *m2_s)
{
	if (!valid_uint(dac_s, 0, 255) || !valid_uint(m1_s, 0, 14) || !valid_uint(m2_s, 0, 14))
		return 1;
	if (cfg_root()[0])
		return 0; /* dry-run in host unit test */
	alsa_set_ctl("DAC Playback Volume", atoi(dac_s));
	alsa_set_ctl("ADC MIC1 Capture Volume", atoi(m1_s));
	alsa_set_ctl("ADC MIC2 Capture Volume", atoi(m2_s));
	return 0;
}

static int cmd_set_backlight(const char *raw_s)
{
	char p[160];
	FILE *f;

	if (!valid_uint(raw_s, 1, 65535))
		return 1;
	snprintf(p, sizeof(p), "%s/sys/class/backlight/backlight/brightness", cfg_root());
	f = fopen(p, "w");
	if (!f)
		return 1;
	if (fprintf(f, "%s\n", raw_s) < 0) {
		fclose(f);
		return 1;
	}
	return fclose(f) == 0 ? 0 : 1;
}

static int cmd_set_audio(const char *which, const char *val_s)
{
	const char *ctl;
	int maxv;

	if (!strcmp(which, "dac")) {
		ctl = "DAC Playback Volume";
		maxv = 255;
	} else if (!strcmp(which, "mic1")) {
		ctl = "ADC MIC1 Capture Volume";
		maxv = 14;
	} else if (!strcmp(which, "mic2")) {
		ctl = "ADC MIC2 Capture Volume";
		maxv = 14;
	} else {
		return 1;
	}
	if (!valid_uint(val_s, 0, maxv))
		return 1;
	if (cfg_root()[0])
		return 0;
	return alsa_set_ctl(ctl, atoi(val_s)) == 0 ? 0 : 1;
}

/* ---- Direct Linux HCI Bluetooth helpers (no BlueZ needed) ---- */

struct bt_sockaddr_hci {
	unsigned short hci_family;
	unsigned short hci_dev;
	unsigned short hci_channel;
};

struct bt_hci_filter {
	uint32_t type_mask;
	uint32_t event_mask[2];
	uint16_t opcode;
};

struct bt_scan_item {
	uint8_t addr[6];
	uint8_t addr_type;
	int rssi;
	char name[36];
};

static int cmd_bt_power(const char *onoff)
{
	int s, rc;

	if (strcmp(onoff, "on") != 0 && strcmp(onoff, "off") != 0)
		return 1;
	if (cfg_root()[0])
		return 0;
	s = socket(31 /* AF_BLUETOOTH */, SOCK_RAW | SOCK_CLOEXEC, 1 /* HCI */);
	if (s < 0)
		return 1;
	if (!strcmp(onoff, "on")) {
		rc = ioctl(s, _IOW('H', 201, int), 0);
		if (rc < 0 && errno == EALREADY)
			rc = 0;
	} else {
		rc = ioctl(s, _IOW('H', 202, int), 0);
		if (rc < 0 && errno == EALREADY)
			rc = 0;
	}
	close(s);
	return rc == 0 ? 0 : 1;
}

static int hci_send_cmd(int s, uint16_t opcode, const uint8_t *params, uint8_t plen)
{
	uint8_t pkt[4 + 255];

	pkt[0] = 0x01; /* HCI_COMMAND_PKT */
	pkt[1] = (uint8_t)(opcode & 0xff);
	pkt[2] = (uint8_t)(opcode >> 8);
	pkt[3] = plen;
	if (plen && params)
		memcpy(pkt + 4, params, plen);
	return write(s, pkt, 4 + plen) == (ssize_t)(4 + plen) ? 0 : -1;
}

static int cmp_bt_scan(const void *a, const void *b)
{
	const struct bt_scan_item *x = a, *y = b;

	return y->rssi - x->rssi;
}

static void bt_scan_record(struct bt_scan_item *devs, int *ndevs,
			   const uint8_t *addr, uint8_t addr_type, int rssi,
			   const uint8_t *ad, int dlen)
{
	int i, idx = -1, k;

	for (i = 0; i < *ndevs; i++) {
		if (!memcmp(devs[i].addr, addr, 6)) {
			idx = i;
			break;
		}
	}
	if (idx < 0 && *ndevs < 24) {
		idx = (*ndevs)++;
		memset(&devs[idx], 0, sizeof(devs[idx]));
		memcpy(devs[idx].addr, addr, 6);
		devs[idx].addr_type = addr_type;
		devs[idx].rssi = rssi;
	}
	if (idx < 0)
		return;
	if (rssi > devs[idx].rssi)
		devs[idx].rssi = rssi;
	for (k = 0; k + 2 <= dlen; ) {
		int flen = ad[k];

		if (flen == 0 || k + 1 + flen > dlen)
			break;
		if ((ad[k + 1] == 0x09 || (ad[k + 1] == 0x08 && !devs[idx].name[0])) &&
		    flen > 1) {
			int m, nl = flen - 1;

			if (nl > (int)sizeof(devs[idx].name) - 1)
				nl = (int)sizeof(devs[idx].name) - 1;
			for (m = 0; m < nl; m++) {
				unsigned char c = ad[k + 2 + m];
				devs[idx].name[m] = (c >= 32 && c < 127) ? (char)c : '?';
			}
			devs[idx].name[nl] = '\0';
		}
		k += 1 + flen;
	}
}

static int cmd_bt_scan(void)
{
	struct bt_sockaddr_hci sa;
	struct bt_hci_filter flt;
	struct bt_scan_item devs[24];
	int ndevs = 0, s, i;
	/* BT 5.0 Extended Scan (ESP32-C6, 50% duty cycle for Wi-Fi coex) + legacy fallback */
	uint8_t ev_mask[8] = { 0xff, 0xff, 0xfb, 0xff, 0x07, 0xf8, 0xbf, 0x3d };
	uint8_t le_mask[8] = { 0xff, 0x1f, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
	uint8_t ext_params[8] = { 0x00, 0x00, 0x01, 0x01, 0x60, 0x00, 0x30, 0x00 };
	uint8_t ext_en[6] = { 0x01, 0x00, 0x00, 0x00, 0x00, 0x00 };
	uint8_t ext_dis[6] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
	uint8_t leg_params[7] = { 0x01, 0x60, 0x00, 0x30, 0x00, 0x00, 0x00 };
	uint8_t leg_en[2] = { 0x01, 0x00 };
	uint8_t leg_dis[2] = { 0x00, 0x00 };
	struct timespec t0, now;
	long long end_ms;

	if (cfg_root()[0]) {
		printf("AA:BB:CC:DD:EE:01\t-52\t0\tCoreP4X-BLE-Test\n");
		return 0;
	}

	s = socket(31 /* AF_BLUETOOTH */, SOCK_RAW | SOCK_CLOEXEC, 1 /* HCI */);
	if (s < 0)
		return 1;
	/* Ensure hci0 is up */
	if (ioctl(s, _IOW('H', 201, int), 0) < 0 && errno != EALREADY) {
		close(s);
		return 1;
	}
	memset(&sa, 0, sizeof(sa));
	sa.hci_family = 31;
	sa.hci_dev = 0;
	sa.hci_channel = 0;
	if (bind(s, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		close(s);
		return 1;
	}
	memset(&flt, 0, sizeof(flt));
	flt.type_mask = 1u << 4; /* HCI_EVENT_PKT */
	flt.event_mask[0] = 1u << 0x0e; /* Cmd Complete */
	flt.event_mask[1] = 1u << (0x3e - 32); /* LE Meta Event */
	setsockopt(s, 0 /* SOL_HCI */, 2 /* HCI_FILTER */, &flt, sizeof(flt));

	/* Enable LE Meta + Extended Advertising Report events, then start BT 5.0 scan */
	hci_send_cmd(s, 0x0c01, ev_mask, 8);
	hci_send_cmd(s, 0x2001, le_mask, 8);
	hci_send_cmd(s, 0x2042, ext_dis, 6);
	hci_send_cmd(s, 0x200c, leg_dis, 2);
	usleep(30000);
	hci_send_cmd(s, 0x2041, ext_params, 8);
	hci_send_cmd(s, 0x2042, ext_en, 6);
	hci_send_cmd(s, 0x200b, leg_params, 7);
	hci_send_cmd(s, 0x200c, leg_en, 2);

	clock_gettime(CLOCK_MONOTONIC, &t0);
	end_ms = (long long)t0.tv_sec * 1000LL + t0.tv_nsec / 1000000 + 3000;

	for (;;) {
		struct pollfd pfd = { .fd = s, .events = POLLIN };
		uint8_t buf[512];
		long long rem;
		ssize_t n;

		clock_gettime(CLOCK_MONOTONIC, &now);
		rem = end_ms - ((long long)now.tv_sec * 1000LL + now.tv_nsec / 1000000);
		if (rem <= 0)
			break;
		if (poll(&pfd, 1, (int)(rem > 250 ? 250 : rem)) <= 0)
			continue;
		n = read(s, buf, sizeof(buf));
		if (n < 15 || buf[0] != 0x04 || buf[1] != 0x3e)
			continue;

		if (buf[3] == 0x0d) {
			/* LE Extended Advertising Report */
			int num_rep = buf[4];
			int pos = 5;

			while (num_rep-- > 0 && pos + 24 <= n) {
				uint8_t addr_type = buf[pos + 2];
				const uint8_t *addr = &buf[pos + 3];
				int rssi = (int)(int8_t)buf[pos + 13];
				int dlen = buf[pos + 23];

				if (pos + 24 + dlen > n)
					break;
				bt_scan_record(devs, &ndevs, addr, addr_type, rssi,
					       &buf[pos + 24], dlen);
				pos += 24 + dlen;
			}
		} else if (buf[3] == 0x02) {
			/* Legacy LE Advertising Report */
			int num_rep = buf[4];
			int pos = 5;

			while (num_rep-- > 0 && pos + 10 <= n) {
				uint8_t addr_type = buf[pos + 1];
				const uint8_t *addr = &buf[pos + 2];
				int dlen = buf[pos + 8];
				int rssi;

				if (pos + 10 + dlen > n)
					break;
				rssi = (int)(int8_t)buf[pos + 9 + dlen];
				bt_scan_record(devs, &ndevs, addr, addr_type, rssi,
					       &buf[pos + 9], dlen);
				pos += 10 + dlen;
			}
		}
	}

	hci_send_cmd(s, 0x2042, ext_dis, 6);
	hci_send_cmd(s, 0x200c, leg_dis, 2);
	close(s);

	if (ndevs > 1)
		qsort(devs, (size_t)ndevs, sizeof(devs[0]), cmp_bt_scan);
	for (i = 0; i < ndevs; i++) {
		printf("%02X:%02X:%02X:%02X:%02X:%02X\t%d\t%u\t%s\n",
		       devs[i].addr[5], devs[i].addr[4], devs[i].addr[3],
		       devs[i].addr[2], devs[i].addr[1], devs[i].addr[0],
		       devs[i].rssi, devs[i].addr_type, devs[i].name);
	}
	return 0;
}

static int cmd_set_cpugov(const char *gov)
{
	char etc[160], dir[200], p[220];
	FILE *f;

	if (strcmp(gov, "ondemand") != 0 && strcmp(gov, "performance") != 0 &&
	    strcmp(gov, "powersave") != 0)
		return 1;
	snprintf(p, sizeof(p), "%s/sys/devices/system/cpu/cpufreq/policy0/scaling_governor",
		 cfg_root());
	f = fopen(p, "w");
	if (f) {
		fprintf(f, "%s\n", gov);
		fclose(f);
	} else if (!cfg_root()[0]) {
		return 1;
	}
	get_etc_dir(etc, sizeof(etc));
	snprintf(dir, sizeof(dir), "%s/conf.d", etc);
	mkdir(dir, 0755);
	snprintf(p, sizeof(p), "%s/corep4x", dir);
	return update_kv_file(p, "CPU_GOV", gov) == 0 ? 0 : 1;
}

static int cmd_sleep1(void)
{
	if (cfg_root()[0]) {
		signal_sleepd(SIGUSR1);
		return 0;
	}
	return signal_sleepd(SIGUSR1) == 0 ? 0 : 1;
}

static int cmd_power(const char *act)
{
	int wake_min;
	time_t now;

	if (strcmp(act, "standby") != 0 && strcmp(act, "reboot") != 0 &&
	    strcmp(act, "poweroff") != 0)
		return 1;
	if (cfg_root()[0])
		return 0; /* dry-run in unit test */

	now = time(NULL);
	if (now > 1577836800)
		set_rtc_from_epoch(now, 0);
	if (!strcmp(act, "standby")) {
		wake_min = read_wake_rtc_min();
		if (wake_min > 0 && now > 1577836800)
			set_rtc_from_epoch(now + (time_t)wake_min * 60, 1);
	}
	sync();
	if (!strcmp(act, "reboot"))
		return reboot(RB_AUTOBOOT) == 0 ? 0 : 1;
	return reboot(RB_POWER_OFF) == 0 ? 0 : 1;
}

#ifdef MULTICALL
int cfg_helper_main(int argc, char **argv)
#else
int main(int argc, char **argv)
#endif
{
	if (argc < 2)
		return 1;

	/* Elevate euid -> uid/gid for child tools like rc-service and conf writes */
	if (geteuid() == 0) {
		if (setgid(0) != 0 || setuid(0) != 0)
			return 1;
	}

	if (!strcmp(argv[1], "set-hostname") && argc == 3)
		return cmd_set_hostname(argv[2]);
	if (!strcmp(argv[1], "set-tz") && argc == 3)
		return cmd_set_tz(argv[2]);
	if (!strcmp(argv[1], "set-time") && argc == 3)
		return cmd_set_time(argv[2]);
	if (!strcmp(argv[1], "set-conf") && argc == 5)
		return cmd_set_conf(argv[2], argv[3], argv[4]);
	if (!strcmp(argv[1], "set-backlight") && argc == 3)
		return cmd_set_backlight(argv[2]);
	if (!strcmp(argv[1], "set-audio") && argc == 4)
		return cmd_set_audio(argv[2], argv[3]);
	if (!strcmp(argv[1], "set-cpugov") && argc == 3)
		return cmd_set_cpugov(argv[2]);
	if (!strcmp(argv[1], "bt-power") && argc == 3)
		return cmd_bt_power(argv[2]);
	if (!strcmp(argv[1], "bt-scan") && argc == 2)
		return cmd_bt_scan();
	if (!strcmp(argv[1], "svc-boot") && argc == 4)
		return cmd_svc_boot(argv[2], argv[3]);
	if (!strcmp(argv[1], "svc-action") && argc == 4)
		return cmd_svc_action(argv[2], argv[3]);
	if (!strcmp(argv[1], "sleep1") && argc == 2)
		return cmd_sleep1();
	if (!strcmp(argv[1], "init-audio") && argc == 5)
		return cmd_init_audio(argv[2], argv[3], argv[4]);
	if (!strcmp(argv[1], "power") && argc == 3)
		return cmd_power(argv[2]);
	return 1;
}
