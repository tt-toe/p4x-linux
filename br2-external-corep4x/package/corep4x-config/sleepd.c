// SPDX-License-Identifier: GPL-2.0-only
/*
 * corep4x-sleepd - 2-stage sleep monitor for M5Stack CoreP4X.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/rtc.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MAX_EVDEV 16

static volatile sig_atomic_t g_reload = 1;
static volatile sig_atomic_t g_sleep1_now = 0;
static volatile sig_atomic_t g_quit = 0;

static int cfg_sleep1 = 0;
static int cfg_sleep2 = 0;
static int cfg_on_usb = 0;
static int cfg_wake_rtc = 0;

static int ev_fds[MAX_EVDEV];
static int nev_fds = 0;
static int stage1 = 0;
static int saved_bl = -1;

static void on_sig(int sig)
{
	if (sig == SIGHUP)
		g_reload = 1;
	else if (sig == SIGUSR1)
		g_sleep1_now = 1;
	else
		g_quit = 1;
}

static long long now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

static int read_int(const char *path, int *out)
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

static void write_int(const char *path, int v)
{
	FILE *f = fopen(path, "w");

	if (!f)
		return;
	fprintf(f, "%d\n", v);
	fclose(f);
}

static int is_on_usb_power(void);

static int hw_light_sleep_available(void)
{
	return access("/sys/power/p4_wakeup_cause", R_OK) == 0 &&
	       access("/sys/power/state", W_OK) == 0;
}

static int enter_hw_light_sleep(int arm_stage2_timer, int *woke_by_timer)
{
	int fd;
	ssize_t n;
	FILE *f;
	char cause[64] = "";

	if (woke_by_timer)
		*woke_by_timer = 0;

	write_int("/sys/power/p4_wakeup_gpio1", 1);
	if (arm_stage2_timer && cfg_sleep2 > 0 && (cfg_on_usb || !is_on_usb_power()))
		write_int("/sys/power/p4_wakeup_timer_ms", cfg_sleep2 * 1000);
	else
		write_int("/sys/power/p4_wakeup_timer_ms", 0);

	fd = open("/sys/power/state", O_WRONLY);
	if (fd < 0)
		return -1;
	n = write(fd, "mem\n", 4);
	close(fd);
	if (n < 3)
		return -1;

	f = fopen("/sys/power/p4_wakeup_cause", "r");
	if (f) {
		if (fgets(cause, sizeof(cause), f) && !strncmp(cause, "timer", 5)) {
			if (woke_by_timer)
				*woke_by_timer = 1;
		}
		fclose(f);
	}
	return 0;
}

static void load_config(void)
{
	FILE *f = fopen("/etc/conf.d/corep4x", "r");
	char line[128];

	cfg_sleep1 = 0;
	cfg_sleep2 = 0;
	cfg_on_usb = 0;
	cfg_wake_rtc = 0;
	if (!f)
		return;
	while (fgets(line, sizeof(line), f)) {
		if (!strncmp(line, "SLEEP1_SEC=", 11))
			cfg_sleep1 = atoi(line + 11);
		else if (!strncmp(line, "SLEEP2_SEC=", 11))
			cfg_sleep2 = atoi(line + 11);
		else if (!strncmp(line, "SLEEP_ON_USB=", 13))
			cfg_on_usb = atoi(line + 13) ? 1 : 0;
		else if (!strncmp(line, "WAKE_RTC_MIN=", 13))
			cfg_wake_rtc = atoi(line + 13);
	}
	fclose(f);
}

static void close_evdevs(void)
{
	int i;

	for (i = 0; i < nev_fds; i++)
		close(ev_fds[i]);
	nev_fds = 0;
}

static void open_evdevs(void)
{
	DIR *d;
	struct dirent *de;

	close_evdevs();
	d = opendir("/dev/input");
	if (!d)
		return;
	while ((de = readdir(d)) != NULL && nev_fds < MAX_EVDEV) {
		char p[280];
		int fd;

		if (strncmp(de->d_name, "event", 5) != 0)
			continue;
		snprintf(p, sizeof(p), "/dev/input/%s", de->d_name);
		fd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd >= 0)
			ev_fds[nev_fds++] = fd;
	}
	closedir(d);
}

static void enter_stage1(void)
{
	int cur = 0, max_bl = 0;

	if (stage1)
		return;
	if (read_int("/sys/class/backlight/backlight/brightness", &cur) == 0 && cur > 0) {
		saved_bl = cur;
	} else if (saved_bl <= 0) {
		if (read_int("/sys/class/backlight/backlight/max_brightness", &max_bl) == 0 && max_bl > 0)
			saved_bl = max_bl / 2;
		else
			saved_bl = 50;
	}
	write_int("/sys/class/backlight/backlight/brightness", 0);
	stage1 = 1;
}

static void wake_stage1(void)
{
	int cur = -1;

	if (!stage1) {
		if (read_int("/sys/class/backlight/backlight/brightness", &cur) != 0 || cur > 0)
			return;
	}
	if (saved_bl <= 0) {
		int max_bl = 0;
		if (read_int("/sys/class/backlight/backlight/max_brightness", &max_bl) == 0 && max_bl > 0)
			saved_bl = max_bl / 2;
		else
			saved_bl = 512;
	}
	write_int("/sys/class/backlight/backlight/brightness", saved_bl);
	stage1 = 0;
}

static int is_on_usb_power(void)
{
	DIR *d = opendir("/sys/bus/i2c/devices");
	struct dirent *de;
	int on_usb = 0;

	if (!d)
		return 1; /* fail-safe: assume USB power if sysfs unavailable */
	while ((de = readdir(d)) != NULL) {
		size_t dl = strlen(de->d_name);
		char p[320];
		int src = -1, vin = 0, vbat = 0;

		if (dl < 5 || strcmp(de->d_name + dl - 5, "-006e") != 0)
			continue;
		snprintf(p, sizeof(p), "/sys/bus/i2c/devices/%s/pwr_src", de->d_name);
		if (read_int(p, &src) == 0 && (src == 0 || (src & 1))) {
			on_usb = 1;
			break;
		}
		snprintf(p, sizeof(p), "/sys/bus/i2c/devices/%s/vin_mv", de->d_name);
		if (read_int(p, &vin) == 0 && vin > 300) {
			on_usb = 1;
			break;
		}
		snprintf(p, sizeof(p), "/sys/bus/i2c/devices/%s/vbat_mv", de->d_name);
		if (read_int(p, &vbat) == 0 && vbat < 2500) {
			on_usb = 1;
			break;
		}
		break;
	}
	closedir(d);
	return on_usb;
}

static void enter_stage2_standby(void)
{
	time_t now = time(NULL);
	int fd;

	if (!cfg_on_usb && is_on_usb_power())
		return;

	if (now > 1577836800) {
		fd = open("/dev/rtc0", O_RDWR | O_CLOEXEC);
		if (fd >= 0) {
			struct tm tm;
			struct rtc_time rt;

			if (gmtime_r(&now, &tm)) {
				memset(&rt, 0, sizeof(rt));
				rt.tm_sec = tm.tm_sec;
				rt.tm_min = tm.tm_min;
				rt.tm_hour = tm.tm_hour;
				rt.tm_mday = tm.tm_mday;
				rt.tm_mon = tm.tm_mon;
				rt.tm_year = tm.tm_year;
				ioctl(fd, RTC_SET_TIME, &rt);
			}
			if (cfg_wake_rtc > 0) {
				time_t wt = now + (time_t)cfg_wake_rtc * 60;
				struct rtc_wkalrm alm;

				if (gmtime_r(&wt, &tm)) {
					memset(&alm, 0, sizeof(alm));
					alm.enabled = 1;
					alm.time.tm_sec = tm.tm_sec;
					alm.time.tm_min = tm.tm_min;
					alm.time.tm_hour = tm.tm_hour;
					alm.time.tm_mday = tm.tm_mday;
					alm.time.tm_mon = tm.tm_mon;
					alm.time.tm_year = tm.tm_year;
					ioctl(fd, RTC_WKALM_SET, &alm);
				}
			}
			close(fd);
		}
	}
	sync();
	reboot(RB_POWER_OFF);
}

#ifdef MULTICALL
int sleepd_main(int argc, char **argv)
#else
int main(int argc, char **argv)
#endif
{
	struct pollfd pfds[MAX_EVDEV];
	unsigned char evbuf[256];
	struct stat xst;
	time_t x_sec = 0;
	long x_nsec = 0;
	long long last_act, stage1_at = 0, last_rescan = 0;
	(void)argc;
	(void)argv;

	signal(SIGHUP, on_sig);
	signal(SIGUSR1, on_sig);
	signal(SIGINT, on_sig);
	signal(SIGTERM, on_sig);

	last_act = now_ms();
	open_evdevs();
	if (stat("/run/x11-input", &xst) == 0) {
		x_sec = xst.st_mtim.tv_sec;
		x_nsec = xst.st_mtim.tv_nsec;
	}
	last_rescan = last_act;

	while (!g_quit) {
		int i, r, active = 0;
		long long now;

		if (g_reload) {
			g_reload = 0;
			load_config();
		}
		if (g_sleep1_now) {
			int woke_timer = 0;

			g_sleep1_now = 0;
			/* Wait briefly for key release / finger lift so we don't immediately wake. */
			usleep(400000);
			for (i = 0; i < nev_fds; i++)
				while (read(ev_fds[i], evbuf, sizeof(evbuf)) > 0)
					;
			if (stat("/run/x11-input", &xst) == 0) {
				x_sec = xst.st_mtim.tv_sec;
				x_nsec = xst.st_mtim.tv_nsec;
			}
			if (hw_light_sleep_available() &&
			    enter_hw_light_sleep(1, &woke_timer) == 0) {
				if (woke_timer && cfg_sleep2 > 0 &&
				    (cfg_on_usb || !is_on_usb_power())) {
					enter_stage2_standby();
				}
				for (i = 0; i < nev_fds; i++)
					while (read(ev_fds[i], evbuf, sizeof(evbuf)) > 0)
						;
				if (stat("/run/x11-input", &xst) == 0) {
					x_sec = xst.st_mtim.tv_sec;
					x_nsec = xst.st_mtim.tv_nsec;
				}
				last_act = now_ms();
				stage1_at = last_act;
			} else {
				enter_stage1();
				stage1_at = now_ms();
				last_act = stage1_at;
			}
		}

		for (i = 0; i < nev_fds; i++) {
			pfds[i].fd = ev_fds[i];
			pfds[i].events = POLLIN;
			pfds[i].revents = 0;
		}

		r = poll(pfds, (nfds_t)nev_fds, stage1 ? 200 : 1000);
		now = now_ms();

		if (r > 0) {
			for (i = 0; i < nev_fds; i++) {
				if (pfds[i].revents & (POLLERR | POLLHUP | POLLNVAL)) {
					open_evdevs();
					last_rescan = now;
					break;
				}
				if (pfds[i].revents & POLLIN) {
					while (read(ev_fds[i], evbuf, sizeof(evbuf)) > 0)
						active = 1;
				}
			}
		}

		if (stat("/run/x11-input", &xst) == 0 &&
		    (xst.st_mtim.tv_sec != x_sec || xst.st_mtim.tv_nsec != x_nsec)) {
			x_sec = xst.st_mtim.tv_sec;
			x_nsec = xst.st_mtim.tv_nsec;
			active = 1;
		}

		if (active) {
			last_act = now;
			wake_stage1();
		} else {
			if (!stage1 && cfg_sleep1 > 0 && now - last_act >= (long long)cfg_sleep1 * 1000LL) {
				int woke_timer = 0;

				/*
				 * Use hardware Light Sleep on battery (or when SLEEP_ON_USB=1).
				 * On USB with SLEEP_ON_USB=0, fall back to software screen-off
				 * so SSH and USB-Serial remain responsive.
				 */
				if (hw_light_sleep_available() &&
				    (cfg_on_usb || !is_on_usb_power()) &&
				    enter_hw_light_sleep(1, &woke_timer) == 0) {
					if (woke_timer && cfg_sleep2 > 0 &&
					    (cfg_on_usb || !is_on_usb_power())) {
						enter_stage2_standby();
					}
					for (i = 0; i < nev_fds; i++)
						while (read(ev_fds[i], evbuf, sizeof(evbuf)) > 0)
							;
					if (stat("/run/x11-input", &xst) == 0) {
						x_sec = xst.st_mtim.tv_sec;
						x_nsec = xst.st_mtim.tv_nsec;
					}
					last_act = now_ms();
					stage1_at = last_act;
				} else {
					enter_stage1();
					stage1_at = now;
				}
			}
			if (cfg_sleep2 > 0) {
				long long base = stage1 ? stage1_at : last_act;
				if (now - base >= (long long)cfg_sleep2 * 1000LL) {
					enter_stage2_standby();
					/* If skipped (e.g., on USB), don't spin: retry in 30s */
					stage1_at = now - (long long)cfg_sleep2 * 1000LL + 30000LL;
					last_act = stage1_at;
				}
			}
		}

		if (now - last_rescan >= 15000LL) {
			open_evdevs();
			last_rescan = now;
		}
	}

	wake_stage1();
	close_evdevs();
	return 0;
}
