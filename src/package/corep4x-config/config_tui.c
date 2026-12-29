// SPDX-License-Identifier: GPL-2.0-only
/*
 * config-tui - lightweight 2-pane ANSI/VT100 TUI for M5Stack CoreP4X.
 * Fits cleanly in 480x480 terminals (st ~52x25, fbcon tty1 60x30) and 80x24 serial.
 * Zero external library dependencies (no ncurses).
 */
#define _GNU_SOURCE
#include "sys_config.h"
#include "wifi_client.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define LEFT_COLS 11

enum {
	CAT_WIFI = 0,
	CAT_BT,
	CAT_DISPLAY,
	CAT_AUDIO,
	CAT_SYSTEM,
	CAT_SERVICES,
	CAT_POWER,
	NCAT
};

static const char *const cat_names[NCAT] = {
	"Wi-Fi", "Bluetooth", "Display", "Audio", "System", "Services", "Power",
};

enum {
	FORM_NONE = 0,
	FORM_WIFI_PASS,
	FORM_WIFI_OTHER,
	FORM_HOSTNAME,
	FORM_TIME,
};

static struct termios orig_term;
static int term_raw = 0;
static volatile sig_atomic_t g_resized = 0;
static volatile sig_atomic_t g_quit = 0;

static int rows = 24, cols = 52;
static struct wifi_state wifi;
static struct sys_state sys_st;

static int cur_cat = CAT_WIFI;
static int pane = 1; /* 0 = categories, 1 = items */
static int sel_item[NCAT] = { 0, 0, 0, 0, 0, 0, 0 };
static int top_item[NCAT] = { 0, 0, 0, 0, 0, 0, 0 };
static int confirm_power = 0;

static int form_mode = FORM_NONE;
static int form_focus = 0;
static int form_show = 0;
static char f_val1[65];
static char f_val2[65];

static void restore_term(void)
{
	if (term_raw) {
		const char *seq = "\033[?25h\033[0m\033[?1049l";
		ssize_t unused = write(STDOUT_FILENO, seq, strlen(seq));
		(void)unused;
		tcsetattr(STDIN_FILENO, TCSAFLUSH, &orig_term);
		term_raw = 0;
	}
}

static void on_sig(int sig)
{
	if (sig == SIGWINCH)
		g_resized = 1;
	else
		g_quit = 1;
}

static void query_size(void)
{
	struct winsize ws;

	if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col >= 40 && ws.ws_row >= 16) {
		cols = ws.ws_col;
		rows = ws.ws_row;
	} else {
		cols = 52;
		rows = 24;
	}
}

static int item_count(int cat)
{
	switch (cat) {
	case CAT_WIFI: return wifi.nap;
	case CAT_BT: return 2 + sys_st.nbt_devs;
	case CAT_DISPLAY: return 4;
	case CAT_AUDIO: return 4;
	case CAT_SYSTEM: return 6;
	case CAT_SERVICES: return sys_st.nsvcs;
	case CAT_POWER: return 9;
	}
	return 0;
}

static void pad_str(char *dst, size_t dsz, const char *src, int w)
{
	int i = 0;

	if (w < 0) w = 0;
	if ((size_t)w >= dsz) w = (int)dsz - 1;
	while (i < w && src[i]) {
		unsigned char c = (unsigned char)src[i];
		dst[i] = (c >= 32 && c < 127) ? (char)c : '?';
		i++;
	}
	while (i < w)
		dst[i++] = ' ';
	dst[i] = '\0';
}

static void fmt_lr(char *dst, size_t dsz, const char *l, const char *r, int w)
{
	int rl = (int)strlen(r), ll, gap;
	char lb[128], rb[128];

	if (w < 4) {
		pad_str(dst, dsz, l, w);
		return;
	}
	if (rl > w - 2)
		rl = w - 2;
	ll = w - rl - 1;
	pad_str(lb, sizeof(lb), l, ll);
	pad_str(rb, sizeof(rb), r, rl);
	gap = w - (int)strlen(lb) - (int)strlen(rb);
	if (gap < 0) gap = 0;
	snprintf(dst, dsz, "%s%*s%s", lb, gap, "", rb);
}

static void render(void)
{
	int rw = cols - LEFT_COLS - 1;
	int body_rows = rows - 3; /* row 1: title, rows 2..H-2: body, H-1: msg, H: keys */
	int list_rows = body_rows - 3; /* 2 status lines + 1 divider */
	int r, i;
	char lbuf[64], rbuf[256], line[256], s1[128] = "", s2[128] = "";

	if (rw < 20) rw = 20;
	if (list_rows < 3) list_rows = 3;

	/* Title bar */
	fputs("\033[H\033[?25l", stdout);
	snprintf(line, sizeof(line), " CoreP4X Config [%s]",
		 pane == 0 ? "Categories" : cat_names[cur_cat]);
	pad_str(rbuf, sizeof(rbuf), line, cols);
	printf("\033[1;37;44m%s\033[0m\n", rbuf);

	/* Right pane status lines */
	if (cur_cat == CAT_WIFI) {
		if (wifi.message[0])
			snprintf(s1, sizeof(s1), "! %s", wifi.message);
		else if (!strcmp(wifi.st_name, "connected"))
			snprintf(s1, sizeof(s1), "Connected: %s", wifi.st_ssid);
		else if (!strcmp(wifi.st_name, "connecting"))
			snprintf(s1, sizeof(s1), "Connecting: %s", wifi.st_ssid);
		else if (!strcmp(wifi.st_name, "dhcp"))
			snprintf(s1, sizeof(s1), "DHCP: %s", wifi.st_ssid);
		else if (!strcmp(wifi.st_name, "failed"))
			snprintf(s1, sizeof(s1), "Failed: %s", wifi.st_ssid);
		else if (!strcmp(wifi.st_name, "no-module"))
			snprintf(s1, sizeof(s1), "No Wi-Fi module");
		else
			snprintf(s1, sizeof(s1), "Wi-Fi: Not connected");

		if (!strcmp(wifi.st_name, "connected"))
			snprintf(s2, sizeof(s2), "%s %ddBm", wifi.st_ip, wifi.st_rssi);
		else if (wifi.scanning)
			snprintf(s2, sizeof(s2), "Scanning...");
		else
			snprintf(s2, sizeof(s2), "%s", wifi.st_text);
	} else if (cur_cat == CAT_BT) {
		if (sys_st.bt_avail) {
			snprintf(s1, sizeof(s1), "Bluetooth hci0: %s",
				 sys_st.bt_up ? "ON" : "OFF");
			snprintf(s2, sizeof(s2), "MAC: %s  s:Scan", sys_st.bt_addr);
		} else {
			snprintf(s1, sizeof(s1), "No Bluetooth adapter");
			snprintf(s2, sizeof(s2), "Check Stamp-AddOn C6");
		}
	} else if (cur_cat == CAT_POWER) {
		if (sys_st.pmic_avail) {
			snprintf(s1, sizeof(s1), "Src:%s VBAT:%dmV",
				 sys_pwr_src_name(sys_st.pwr_src), sys_st.vbat_mv);
			snprintf(s2, sizeof(s2), "VIN:%dmV 5V:%dmV",
				 sys_st.vin_mv, sys_st.v5inout_mv);
		} else {
			snprintf(s1, sizeof(s1), "Power & Sleep");
			snprintf(s2, sizeof(s2), "Light Sleep / Deep Sleep");
		}
	} else {
		snprintf(s1, sizeof(s1), "%s Settings", cat_names[cur_cat]);
		snprintf(s2, sizeof(s2), "%s",
			 cur_cat == CAT_SERVICES && sys_st.in_chroot ?
			 "Boot toggles (console for live)" : "Left/Right:Adj Enter:Act");
	}

	/* Scroll window adjustment */
	{
		int total = item_count(cur_cat);
		int sel = (cur_cat == CAT_WIFI) ? wifi.sel : sel_item[cur_cat];
		int top = top_item[cur_cat];

		if (sel >= total && total > 0) {
			sel = total - 1;
			if (cur_cat == CAT_WIFI) wifi.sel = sel;
			else sel_item[cur_cat] = sel;
		}
		if (sel >= 0 && sel < top) top = sel;
		if (sel >= top + list_rows) top = sel - list_rows + 1;
		if (top > total - list_rows) top = total - list_rows;
		if (top < 0) top = 0;
		top_item[cur_cat] = top;
	}

	/* Body rows */
	for (r = 0; r < body_rows; r++) {
		int is_cat = (r < NCAT);
		int cat_sel = (is_cat && r == cur_cat);

		/* Left pane cell */
		if (is_cat) {
			snprintf(line, sizeof(line), "%c%s", cat_sel ? '>' : ' ', cat_names[r]);
			pad_str(lbuf, sizeof(lbuf), line, LEFT_COLS);
		} else {
			pad_str(lbuf, sizeof(lbuf), "", LEFT_COLS);
		}

		if (cat_sel)
			printf("\033[%sm%s\033[0m|", pane == 0 ? "1;37;44" : "7", lbuf);
		else
			printf("%s|", lbuf);

		/* Right pane cell */
		if (r == 0) {
			pad_str(rbuf, sizeof(rbuf), s1, rw);
			printf("\033[1m%s\033[0m\n", rbuf);
			continue;
		}
		if (r == 1) {
			pad_str(rbuf, sizeof(rbuf), s2, rw);
			printf("\033[2m%s\033[0m\n", rbuf);
			continue;
		}
		if (r == 2) {
			for (i = 0; i < rw; i++)
				putchar('-');
			putchar('\n');
			continue;
		}

		if (form_mode != FORM_NONE) {
			int fr = r - 3;
			char stars[65];

			memset(stars, '*', sizeof(stars));
			stars[strlen(f_val2)] = '\0';
			rbuf[0] = '\0';
			if (form_mode == FORM_WIFI_PASS || form_mode == FORM_WIFI_OTHER) {
				if (fr == 0)
					snprintf(rbuf, sizeof(rbuf), "SSID:");
				else if (fr == 1)
					snprintf(rbuf, sizeof(rbuf), "%c[%s]",
						 form_focus == 0 ? '>' : ' ', f_val1);
				else if (fr == 3)
					snprintf(rbuf, sizeof(rbuf), "Password (%s):",
						 form_show ? "shown" : "hidden, ^S toggle");
				else if (fr == 4)
					snprintf(rbuf, sizeof(rbuf), "%c[%s]",
						 form_focus == 1 ? '>' : ' ',
						 form_show ? f_val2 : stars);
				else if (fr == 6)
					snprintf(rbuf, sizeof(rbuf), "Enter:Connect  Esc:Cancel");
			} else if (form_mode == FORM_HOSTNAME) {
				if (fr == 0) snprintf(rbuf, sizeof(rbuf), "New Hostname:");
				else if (fr == 1) snprintf(rbuf, sizeof(rbuf), ">[%s]", f_val1);
				else if (fr == 3) snprintf(rbuf, sizeof(rbuf), "Enter:Apply  Esc:Cancel");
			} else if (form_mode == FORM_TIME) {
				if (fr == 0) snprintf(rbuf, sizeof(rbuf), "UTC (YYYY-MM-DD HH:MM):");
				else if (fr == 1) snprintf(rbuf, sizeof(rbuf), ">[%s]", f_val1);
				else if (fr == 3) snprintf(rbuf, sizeof(rbuf), "Enter:Apply  Esc:Cancel");
			}
			pad_str(line, sizeof(line), rbuf, rw);
			printf("%s\n", line);
			continue;
		}

		/* Item rows */
		{
			int idx = top_item[cur_cat] + (r - 3);
			int total = item_count(cur_cat);
			int sel = (cur_cat == CAT_WIFI) ? wifi.sel : sel_item[cur_cat];
			int hl = (idx == sel && pane == 1 && idx < total);
			char vbuf[64] = "";

			if (idx >= total) {
				if (idx == 0 && cur_cat == CAT_WIFI && !wifi.scanning && wifi.fd >= 0)
					pad_str(line, sizeof(line), " No networks found", rw);
				else
					pad_str(line, sizeof(line), "", rw);
				printf("%s\n", line);
				continue;
			}

			if (cur_cat == CAT_WIFI) {
				const struct wifi_ap *a = &wifi.aps[idx];
				int bars = a->rssi >= -60 ? 4 : a->rssi >= -70 ? 3 : a->rssi >= -80 ? 2 : 1;
				char left[64];

				snprintf(left, sizeof(left), "%.*s%.*s %s",
					 bars, "||||", 4 - bars, "....", a->ssid);
				snprintf(vbuf, sizeof(vbuf), "%s%s",
					 wifi_is_current(&wifi, a->ssid) ? "* " :
					 a->saved ? "+ " : "",
					 wifi_auth_name(a->auth));
				fmt_lr(line, sizeof(line), left, vbuf, rw);
			} else if (cur_cat == CAT_BT) {
				if (idx == 0) {
					fmt_lr(line, sizeof(line), "Power",
					       !sys_st.bt_avail ? "N/A" :
					       sys_st.bt_up ? "[ON]" : "[OFF]", rw);
				} else if (idx == 1) {
					fmt_lr(line, sizeof(line), "Scan BLE (3s)", "[Scan]", rw);
				} else {
					const struct bt_dev *d = &sys_st.bt_devs[idx - 2];
					snprintf(vbuf, sizeof(vbuf), "%ddBm", d->rssi);
					fmt_lr(line, sizeof(line),
					       d->name[0] ? d->name : d->addr, vbuf, rw);
				}
			} else if (cur_cat == CAT_DISPLAY) {
				if (idx == 0) {
					snprintf(vbuf, sizeof(vbuf), "[%3d%%]", sys_st.bl_pct);
					fmt_lr(line, sizeof(line), "Backlight",
					       sys_st.bl_avail ? vbuf : "N/A", rw);
				} else if (idx == 1) {
					fmt_lr(line, sizeof(line), "X11 on Boot",
					       sys_st.x11_autostart ? "[ON]" : "[OFF]", rw);
				} else if (idx == 2) {
					fmt_lr(line, sizeof(line), "X11 User", sys_st.x11_user, rw);
				} else {
					fmt_lr(line, sizeof(line), "Save Defaults", "[Enter]", rw);
				}
			} else if (cur_cat == CAT_AUDIO) {
				if (idx == 0) {
					snprintf(vbuf, sizeof(vbuf), "%d%%",
						 sys_st.dac_max > 0 ? sys_st.dac_vol * 100 / sys_st.dac_max : 0);
					fmt_lr(line, sizeof(line), "Speaker Vol",
					       sys_st.audio_avail ? vbuf : "N/A", rw);
				} else if (idx == 1) {
					snprintf(vbuf, sizeof(vbuf), "%d/%d", sys_st.mic1_gain, sys_st.mic1_max);
					fmt_lr(line, sizeof(line), "Mic 1 Gain",
					       sys_st.audio_avail ? vbuf : "N/A", rw);
				} else if (idx == 2) {
					snprintf(vbuf, sizeof(vbuf), "%d/%d", sys_st.mic2_gain, sys_st.mic2_max);
					fmt_lr(line, sizeof(line), "Mic 2 Gain",
					       sys_st.audio_avail ? vbuf : "N/A", rw);
				} else {
					fmt_lr(line, sizeof(line), "Save Defaults", "[Enter]", rw);
				}
			} else if (cur_cat == CAT_SYSTEM) {
				if (idx == 0) {
					fmt_lr(line, sizeof(line), "Hostname", sys_st.hostname, rw);
				} else if (idx == 1) {
					time_t now = time(NULL);
					struct tm tm;
					gmtime_r(&now, &tm);
					strftime(vbuf, sizeof(vbuf), "%Y-%m-%d %H:%M", &tm);
					fmt_lr(line, sizeof(line), "UTC Time", vbuf, rw);
				} else if (idx == 2) {
					fmt_lr(line, sizeof(line), "Timezone", sys_st.tz, rw);
				} else if (idx == 3) {
					snprintf(vbuf, sizeof(vbuf), "%.1f/%.1fM",
						 sys_st.mem_avail_kb / 1024.0,
						 sys_st.mem_total_kb / 1024.0);
					fmt_lr(line, sizeof(line), "RAM Free", vbuf, rw);
				} else if (idx == 4) {
					snprintf(vbuf, sizeof(vbuf), "%ldh%02ldm",
						 sys_st.uptime_sec / 3600,
						 (sys_st.uptime_sec % 3600) / 60);
					fmt_lr(line, sizeof(line), "Uptime", vbuf, rw);
				} else {
					if (sys_st.flash_free_kb >= 0)
						snprintf(vbuf, sizeof(vbuf), "fl:%ldK d:%s",
							 sys_st.flash_free_kb,
							 sys_st.data_mounted ? "ok" : "no");
					else
						snprintf(vbuf, sizeof(vbuf), "/data:%s",
							 sys_st.data_mounted ? "ok" : "no");
					fmt_lr(line, sizeof(line), "Storage", vbuf, rw);
				}
			} else if (cur_cat == CAT_SERVICES) {
				const struct svc_entry *e = &sys_st.svcs[idx];
				snprintf(vbuf, sizeof(vbuf), "%s b:%s",
					 e->running ? "RUN" : "stp",
					 e->enabled ? "ON" : "--");
				fmt_lr(line, sizeof(line), e->name, vbuf, rw);
			} else if (cur_cat == CAT_POWER) {
				if (idx == 0) {
					if (sys_st.cpu_freq_avail)
						snprintf(vbuf, sizeof(vbuf), "%s %dM",
							 sys_st.cpu_gov, sys_st.cpu_cur_mhz);
					else
						snprintf(vbuf, sizeof(vbuf), "N/A");
					fmt_lr(line, sizeof(line), "CPU Gov", vbuf, rw);
				} else if (idx == 1) {
					sys_fmt_duration(sys_st.sleep1_sec, vbuf, sizeof(vbuf));
					fmt_lr(line, sizeof(line), "Light Sleep", vbuf, rw);
				} else if (idx == 2) {
					sys_fmt_duration(sys_st.sleep2_sec, vbuf, sizeof(vbuf));
					fmt_lr(line, sizeof(line), "Deep Sleep", vbuf, rw);
				} else if (idx == 3) {
					fmt_lr(line, sizeof(line), "Sleep on USB",
					       sys_st.sleep_on_usb ? "Allow" : "Awake", rw);
				} else if (idx == 4) {
					if (sys_st.wake_rtc_min > 0)
						snprintf(vbuf, sizeof(vbuf), "%dm", sys_st.wake_rtc_min);
					else
						snprintf(vbuf, sizeof(vbuf), "Off");
					fmt_lr(line, sizeof(line), "RTC Wake Timer", vbuf, rw);
				} else if (idx == 5) {
					fmt_lr(line, sizeof(line), "Sleep Now", "[Sleep]", rw);
				} else if (idx == 6) {
					fmt_lr(line, sizeof(line), "Deep Sleep Now",
					       confirm_power == 6 ? "CONFIRM?" : "[Sleep]", rw);
				} else if (idx == 7) {
					fmt_lr(line, sizeof(line), "Reboot",
					       confirm_power == 7 ? "CONFIRM?" : "[Run]", rw);
				} else {
					fmt_lr(line, sizeof(line), "Power Off",
					       confirm_power == 8 ? "CONFIRM?" : "[Run]", rw);
				}
			}

			if (hl)
				printf("\033[1;37;44m%s\033[0m\n", line);
			else
				printf("%s\n", line);
		}
	}

	/* Status line */
	pad_str(rbuf, sizeof(rbuf),
		sys_st.status[0] ? sys_st.status : (wifi.message[0] ? wifi.message : ""), cols);
	printf("\033[36m%s\033[0m\n", rbuf);

	/* Footer key help */
	if (form_mode != FORM_NONE)
		snprintf(line, sizeof(line), " Enter:OK  Tab:Field  ^S:Show  Esc:Cancel");
	else if (cur_cat == CAT_WIFI)
		snprintf(line, sizeof(line), " Tab:Pane s:Scan f:Forget o:Other Ent:Conn q:Quit");
	else if (cur_cat == CAT_SERVICES)
		snprintf(line, sizeof(line), " Tab:Pane Ent:Boot x:Start/Stop r:Ref q:Quit");
	else
		snprintf(line, sizeof(line), " Tab:Pane Up/Dn:Sel Lt/Rt:Adj Ent:Act q:Quit");
	pad_str(rbuf, sizeof(rbuf), line, cols);
	printf("\033[7m%s\033[0m", rbuf);
	fflush(stdout);
}

/* ---- Actions ---- */

static void form_open_wifi(const char *ssid)
{
	form_mode = ssid ? FORM_WIFI_PASS : FORM_WIFI_OTHER;
	form_focus = ssid ? 1 : 0;
	form_show = 0;
	snprintf(f_val1, sizeof(f_val1), "%s", ssid ? ssid : "");
	f_val2[0] = '\0';
	wifi.message[0] = '\0';
}

static void form_close(void)
{
	form_mode = FORM_NONE;
	memset(f_val2, 0, sizeof(f_val2));
}

static void form_submit(void)
{
	if (form_mode == FORM_WIFI_PASS || form_mode == FORM_WIFI_OTHER) {
		size_t n = strlen(f_val2);

		if (!f_val1[0]) {
			snprintf(wifi.message, sizeof(wifi.message), "Enter SSID");
			form_focus = 0;
		} else if (n < 8 && (n || form_mode == FORM_WIFI_PASS)) {
			snprintf(wifi.message, sizeof(wifi.message), "Password >= 8 chars");
			form_focus = 1;
		} else {
			wifi_cmd(&wifi, "connect", f_val1, f_val2);
			wifi.bad_ssid[0] = '\0';
			form_close();
		}
	} else if (form_mode == FORM_HOSTNAME) {
		if (sys_set_hostname(&sys_st, f_val1) == 0)
			form_close();
	} else if (form_mode == FORM_TIME) {
		if (sys_set_utc_time(&sys_st, f_val1) == 0)
			form_close();
	}
}

static void adjust_item(int dir)
{
	int sel = sel_item[cur_cat];

	confirm_power = 0;
	if (cur_cat == CAT_BT) {
		if (sel == 0 && sys_st.bt_avail)
			sys_bt_set_power(&sys_st, !sys_st.bt_up);
	} else if (cur_cat == CAT_DISPLAY) {
		if (sel == 0) sys_set_backlight_pct(&sys_st, sys_st.bl_pct + dir * 10);
		else if (sel == 1) sys_set_x11_autostart(&sys_st, !sys_st.x11_autostart);
		else if (sel == 2) sys_toggle_x11_user(&sys_st);
	} else if (cur_cat == CAT_AUDIO) {
		if (sel == 0) sys_set_dac_vol(&sys_st, sys_st.dac_vol + dir * 13);
		else if (sel == 1) sys_set_mic1_gain(&sys_st, sys_st.mic1_gain + dir);
		else if (sel == 2) sys_set_mic2_gain(&sys_st, sys_st.mic2_gain + dir);
	} else if (cur_cat == CAT_SYSTEM) {
		if (sel == 2) sys_cycle_tz(&sys_st, dir);
	} else if (cur_cat == CAT_POWER) {
		if (sel == 0 && sys_st.cpu_freq_avail) sys_cycle_cpu_gov(&sys_st, dir);
		else if (sel == 1) sys_cycle_sleep1(&sys_st, dir);
		else if (sel == 2) sys_cycle_sleep2(&sys_st, dir);
		else if (sel == 3) sys_toggle_sleep_on_usb(&sys_st);
		else if (sel == 4) sys_cycle_wake_rtc(&sys_st, dir);
	}
}

static void activate_item(void)
{
	int sel = sel_item[cur_cat];

	if (cur_cat == CAT_WIFI) {
		const struct wifi_ap *a;

		if (wifi.sel < 0 || wifi.sel >= wifi.nap)
			return;
		a = &wifi.aps[wifi.sel];
		if (wifi_is_current(&wifi, a->ssid))
			wifi_cmd(&wifi, "disconnect", NULL, NULL);
		else if (a->auth == 5 || a->auth == 1)
			snprintf(wifi.message, sizeof(wifi.message), "Unsupported network");
		else if (wifi_is_open_auth(a->auth))
			wifi_cmd(&wifi, "connect", a->ssid, "");
		else if (a->saved && strcmp(a->ssid, wifi.bad_ssid))
			wifi_cmd(&wifi, "connect", a->ssid, NULL);
		else
			form_open_wifi(a->ssid);
	} else if (cur_cat == CAT_BT) {
		if (sel == 0 && sys_st.bt_avail) {
			sys_bt_set_power(&sys_st, !sys_st.bt_up);
		} else if (sel == 1 && sys_st.bt_avail) {
			snprintf(sys_st.status, sizeof(sys_st.status), "Scanning BLE (3s)...");
			render();
			sys_bt_scan(&sys_st);
		} else if (sel >= 2 && sel - 2 < sys_st.nbt_devs) {
			const struct bt_dev *d = &sys_st.bt_devs[sel - 2];
			snprintf(sys_st.status, sizeof(sys_st.status), "%s (%s %ddBm)",
				 d->addr, d->addr_type ? "Rnd" : "Pub", d->rssi);
		}
	} else if (cur_cat == CAT_DISPLAY) {
		if (sel == 0) sys_set_backlight_pct(&sys_st, sys_st.bl_pct >= 100 ? 10 : sys_st.bl_pct + 10);
		else if (sel == 1) sys_set_x11_autostart(&sys_st, !sys_st.x11_autostart);
		else if (sel == 2) sys_toggle_x11_user(&sys_st);
		else if (sel == 3) sys_save_display_defaults(&sys_st);
	} else if (cur_cat == CAT_AUDIO) {
		if (sel == 3) sys_save_audio_defaults(&sys_st);
		else adjust_item(+1);
	} else if (cur_cat == CAT_SYSTEM) {
		if (sel == 0) {
			form_mode = FORM_HOSTNAME;
			form_focus = 0;
			snprintf(f_val1, sizeof(f_val1), "%s", sys_st.hostname);
		} else if (sel == 1) {
			time_t now = time(NULL);
			struct tm tm;
			gmtime_r(&now, &tm);
			form_mode = FORM_TIME;
			form_focus = 0;
			strftime(f_val1, sizeof(f_val1), "%Y-%m-%d %H:%M", &tm);
		} else if (sel == 2) {
			sys_cycle_tz(&sys_st, +1);
		}
	} else if (cur_cat == CAT_SERVICES) {
		sys_svc_toggle_boot(&sys_st, sel);
	} else if (cur_cat == CAT_POWER) {
		if (sel <= 4) {
			adjust_item(+1);
		} else if (sel == 5) {
			confirm_power = 0;
			sys_trigger_sleep1(&sys_st);
		} else if (sel >= 6 && sel <= 8) {
			if (confirm_power == sel) {
				const char *act = sel == 6 ? "standby" : sel == 7 ? "reboot" : "poweroff";
				confirm_power = 0;
				sys_trigger_power(&sys_st, act);
			} else {
				confirm_power = sel;
				snprintf(sys_st.status, sizeof(sys_st.status),
					 "Press Enter again to confirm");
			}
		}
	}
}

static void select_category(int cat)
{
	if (cat < 0 || cat >= NCAT)
		return;
	form_close();
	confirm_power = 0;
	cur_cat = cat;
	sys_st.status[0] = '\0';
	if (cat != CAT_WIFI)
		sys_refresh(&sys_st);
}

/* Read one key or escape sequence; returns 0 to quit */
static int handle_input(void)
{
	unsigned char b[8];
	ssize_t n = read(STDIN_FILENO, b, 1);

	if (n <= 0)
		return 0;

	/* Escape sequence handling */
	if (b[0] == 27) {
		struct pollfd p = { .fd = STDIN_FILENO, .events = POLLIN };

		if (poll(&p, 1, 30) > 0 && read(STDIN_FILENO, &b[1], 1) == 1) {
			if (b[1] == '[' && poll(&p, 1, 30) > 0 && read(STDIN_FILENO, &b[2], 1) == 1) {
				if (form_mode != FORM_NONE) {
					if ((b[2] == 'A' || b[2] == 'B') && form_mode == FORM_WIFI_OTHER)
						form_focus = !form_focus;
					return 1;
				}
				if (b[2] == 'A') { /* Up */
					confirm_power = 0;
					if (pane == 0) select_category(cur_cat > 0 ? cur_cat - 1 : NCAT - 1);
					else if (cur_cat == CAT_WIFI) { if (wifi.sel > 0) wifi.sel--; }
					else if (sel_item[cur_cat] > 0) sel_item[cur_cat]--;
				} else if (b[2] == 'B') { /* Down */
					confirm_power = 0;
					if (pane == 0) select_category((cur_cat + 1) % NCAT);
					else if (cur_cat == CAT_WIFI) { if (wifi.sel < wifi.nap - 1) wifi.sel++; }
					else if (sel_item[cur_cat] < item_count(cur_cat) - 1) sel_item[cur_cat]++;
				} else if (b[2] == 'D') { /* Left */
					if (pane == 1 && cur_cat == CAT_WIFI) pane = 0;
					else if (pane == 1) adjust_item(-1);
				} else if (b[2] == 'C') { /* Right */
					if (pane == 0) pane = 1;
					else adjust_item(+1);
				}
				return 1;
			}
		}
		/* Plain Esc */
		if (form_mode != FORM_NONE) {
			form_close();
			return 1;
		}
		return 0;
	}

	if (form_mode != FORM_NONE) {
		char *f = (form_focus == 1) ? f_val2 : f_val1;
		size_t max = (form_focus == 1) ? 64 : (form_mode == FORM_WIFI_OTHER ? 32 : 48);
		size_t l = strlen(f);

		if (b[0] == '\r' || b[0] == '\n') {
			if (form_mode == FORM_WIFI_OTHER && form_focus == 0) {
				form_focus = 1;
				return 1;
			}
			form_submit();
		} else if (b[0] == 127 || b[0] == 8) {
			if (l > 0) f[l - 1] = '\0';
		} else if (b[0] == '\t') {
			if (form_mode == FORM_WIFI_OTHER) form_focus = !form_focus;
		} else if (b[0] == 19) { /* Ctrl-S */
			form_show = !form_show;
		} else if (b[0] >= 32 && b[0] < 127 && l < max) {
			f[l] = (char)b[0];
			f[l + 1] = '\0';
		}
		return 1;
	}

	if (b[0] == 'q' || b[0] == 3) /* q or Ctrl-C */
		return 0;
	if (b[0] == '\t') {
		pane = !pane;
		return 1;
	}
	if (b[0] >= '1' && b[0] <= '7') {
		select_category(b[0] - '1');
		pane = 1;
		return 1;
	}

	if (pane == 0) {
		if (b[0] == 'k') select_category(cur_cat > 0 ? cur_cat - 1 : NCAT - 1);
		else if (b[0] == 'j') select_category((cur_cat + 1) % NCAT);
		else if (b[0] == 'l' || b[0] == '\r' || b[0] == '\n') pane = 1;
		return 1;
	}

	switch (b[0]) {
	case 'k':
		confirm_power = 0;
		if (cur_cat == CAT_WIFI) { if (wifi.sel > 0) wifi.sel--; }
		else if (sel_item[cur_cat] > 0) sel_item[cur_cat]--;
		break;
	case 'j':
		confirm_power = 0;
		if (cur_cat == CAT_WIFI) { if (wifi.sel < wifi.nap - 1) wifi.sel++; }
		else if (sel_item[cur_cat] < item_count(cur_cat) - 1) sel_item[cur_cat]++;
		break;
	case 'h':
		if (cur_cat == CAT_WIFI) pane = 0;
		else adjust_item(-1);
		break;
	case 'l':
		adjust_item(+1);
		break;
	case '\r': case '\n':
		activate_item();
		break;
	case 's': case 'r':
		if (cur_cat == CAT_WIFI) wifi_cmd(&wifi, "scan", NULL, NULL);
		else if (cur_cat == CAT_BT && sys_st.bt_avail) {
			snprintf(sys_st.status, sizeof(sys_st.status), "Scanning BLE (3s)...");
			render();
			sys_bt_scan(&sys_st);
		}
		else { sys_refresh(&sys_st); snprintf(sys_st.status, sizeof(sys_st.status), "Refreshed"); }
		break;
	case 'o':
		if (cur_cat == CAT_WIFI) form_open_wifi(NULL);
		break;
	case 'f':
		if (cur_cat == CAT_WIFI && wifi.sel >= 0 && wifi.sel < wifi.nap &&
		    wifi.aps[wifi.sel].saved)
			wifi_cmd(&wifi, "forget", wifi.aps[wifi.sel].ssid, NULL);
		break;
	case 'x':
		if (cur_cat == CAT_SERVICES)
			sys_svc_toggle_run(&sys_st, sel_item[CAT_SERVICES]);
		break;
	}
	return 1;
}

#ifdef MULTICALL
int config_tui_main(int argc, char **argv)
#else
int main(int argc, char **argv)
#endif
{
	struct termios raw;
	int i, run = 1;

	for (i = 1; i + 1 < argc; i++) {
		if (!strcmp(argv[i], "--category")) {
			int c;
			for (c = 0; c < NCAT; c++)
				if (!strcasecmp(argv[i + 1], cat_names[c]) ||
				    (!strcasecmp(argv[i + 1], "wifi") && c == CAT_WIFI))
					cur_cat = c;
		}
	}

	if (tcgetattr(STDIN_FILENO, &orig_term) == 0) {
		raw = orig_term;
		raw.c_iflag &= (tcflag_t)~(ICRNL | IXON | BRKINT | INPCK | ISTRIP);
		raw.c_lflag &= (tcflag_t)~(ECHO | ICANON | ISIG | IEXTEN);
		raw.c_cflag |= CS8;
		raw.c_cc[VMIN] = 1;
		raw.c_cc[VTIME] = 0;
		if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) == 0) {
			term_raw = 1;
			atexit(restore_term);
			fputs("\033[?1049h\033[2J\033[H", stdout);
			fflush(stdout);
		}
	}

	signal(SIGINT, on_sig);
	signal(SIGTERM, on_sig);
	signal(SIGWINCH, on_sig);

	query_size();
	wifi_init(&wifi);
	wifi_open(&wifi);
	sys_init(&sys_st);
	render();

	while (run && !g_quit) {
		struct pollfd p[2] = {
			{ .fd = STDIN_FILENO, .events = POLLIN },
			{ .fd = wifi.fd, .events = POLLIN },
		};
		int r;

		if (g_resized) {
			g_resized = 0;
			query_size();
			fputs("\033[2J", stdout);
			render();
		}

		r = poll(p, 2, wifi.fd < 0 ? 2000 : 3000);
		if (r < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if (r == 0) {
			if (wifi.fd < 0)
				wifi_open(&wifi);
			else if (!strcmp(wifi.st_name, "connected"))
				wifi_cmd(&wifi, "status", NULL, NULL);
			if (cur_cat == CAT_SYSTEM || cur_cat == CAT_POWER)
				sys_refresh(&sys_st);
			render();
			continue;
		}
		if (p[0].revents & (POLLIN | POLLHUP)) {
			run = handle_input();
			if (run)
				render();
		}
		if (run && wifi.fd >= 0 && (p[1].revents & (POLLIN | POLLHUP | POLLERR))) {
			if (wifi_read(&wifi))
				render();
		}
	}

	wifi_close(&wifi);
	restore_term();
	return 0;
}
