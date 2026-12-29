// SPDX-License-Identifier: GPL-2.0-only
/*
 * config-x11 - 2-pane 480x480 configuration dialog for M5Stack CoreP4X.
 * Left pane: categories (Wi-Fi, Display, Audio, System, Services, Power).
 * Right pane: live controls for the selected category. Plain Xlib + Xft.
 */
#define _GNU_SOURCE
#include "sys_config.h"
#include "wifi_client.h"

#include <X11/Xatom.h>
#include <X11/Xft/Xft.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>

#define LEFT_W 100
#define ROW_H 36
#define CAT_H 40
#define BTN_H 40
#define PAD 6
#define LEN(a) ((int)(sizeof(a) / sizeof((a)[0])))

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
	C_BG, C_SIDE, C_FG, C_DIM, C_SEL, C_SELFG,
	C_BTN, C_LINE, C_GOOD, C_BAD, C_BARBG, NCOL
};

static const char *const col_name[NCOL] = {
	"#f4f4f4", "#e6e9ed", "#101010", "#686e76", "#1c5fa8", "#ffffff",
	"#d8dde3", "#b0b6bd", "#187a30", "#b02020", "#cfd6de",
};

enum {
	FORM_NONE = 0,
	FORM_WIFI_PASS,
	FORM_WIFI_OTHER,
	FORM_HOSTNAME,
	FORM_TIME,
};

static Display *dpy;
static Window win;
static Pixmap buf;
static GC gc;
static XftDraw *xd;
static XftFont *font, *font2;
static XftColor col[NCOL];
static int W = 464, H = 436;

static struct wifi_state wifi;
static struct sys_state sys_st;

static int cur_cat = CAT_WIFI;
static int pane = 1; /* 0 = left categories, 1 = right items */
static int sel_item[NCAT] = { 0, 0, 0, 0, 0, 0, 0 };
static int top_item[NCAT] = { 0, 0, 0, 0, 0, 0, 0 };
static int confirm_power = 0; /* 0=none, 5=standby, 6=reboot, 7=poweroff */

/* Modal text form (in right pane) */
static int form_mode = FORM_NONE;
static int form_show = 0;
static int form_focus = 0;
static char f_val1[65];
static char f_val2[65];

/* ---- Drawing helpers ---- */

static int draw_text(int x, int y, int xmax, int c, const char *s)
{
	int left = (int)strlen(s), n;
	FcChar32 u;
	XGlyphInfo g;
	XftFont *f;

	while (left > 0) {
		n = FcUtf8ToUcs4((const FcChar8 *)s, &u, left);
		if (n <= 0) {
			n = 1;
			u = '?';
		}
		f = font;
		if (!XftCharExists(dpy, font, u)) {
			if (!font2)
				font2 = XftFontOpenName(dpy, DefaultScreen(dpy),
							":lang=ja:pixelsize=14");
			if (font2 && XftCharExists(dpy, font2, u))
				f = font2;
		}
		XftTextExtents32(dpy, f, &u, 1, &g);
		if (x + g.xOff > xmax)
			break;
		if (c >= 0)
			XftDrawString32(xd, &col[c], f, x, y, &u, 1);
		x += g.xOff;
		s += n;
		left -= n;
	}
	return x;
}

static void fill_rect(int c, int x, int y, int w, int h)
{
	if (w <= 0 || h <= 0)
		return;
	XSetForeground(dpy, gc, col[c].pixel);
	XFillRectangle(dpy, buf, gc, x, y, (unsigned)w, (unsigned)h);
}

static int base_y(int y, int h)
{
	return y + (h + font->ascent - font->descent) / 2;
}

static int rx(void) { return LEFT_W + 1; }
static int rw(void) { return W - LEFT_W - 1; }
static int list_y(void) { return PAD + 2 * font->height + PAD + 2; }
static int vis_rows(void)
{
	int n = (H - BTN_H - 2 * PAD - list_y()) / ROW_H;

	return n < 1 ? 1 : n;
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

static int nbuttons(void)
{
	if (form_mode == FORM_WIFI_PASS || form_mode == FORM_WIFI_OTHER)
		return 3;
	if (form_mode != FORM_NONE)
		return 2;
	switch (cur_cat) {
	case CAT_WIFI: return 4;
	case CAT_BT: return 3;
	case CAT_DISPLAY: return 4;
	case CAT_AUDIO: return 4;
	case CAT_SYSTEM: return 3;
	case CAT_SERVICES: return 4;
	case CAT_POWER: return 4;
	}
	return 1;
}

static const char *button_label(int i)
{
	if (form_mode == FORM_WIFI_PASS || form_mode == FORM_WIFI_OTHER)
		return i == 0 ? "Connect" : i == 1 ? (form_show ? "Hide" : "Show") : "Cancel";
	if (form_mode != FORM_NONE)
		return i == 0 ? "Apply" : "Cancel";

	switch (cur_cat) {
	case CAT_WIFI:
		if (i == 0)
			return wifi.sel >= 0 && wifi.sel < wifi.nap &&
			       wifi_is_current(&wifi, wifi.aps[wifi.sel].ssid)
			       ? "Discon." : "Connect";
		if (i == 1) return "Scan";
		if (i == 2) return (wifi.sel >= 0 && wifi.sel < wifi.nap &&
				    wifi.aps[wifi.sel].saved) ? "Forget" : "Other";
		return "Close";
	case CAT_BT:
		return i == 0 ? (sys_st.bt_up ? "Off" : "On") : i == 1 ? "Scan" : "Close";
	case CAT_DISPLAY:
		return i == 0 ? "-" : i == 1 ? "+" : i == 2 ? "Act" : "Close";
	case CAT_AUDIO:
		return i == 0 ? "-" : i == 1 ? "+" : i == 2 ? "Save" : "Close";
	case CAT_SYSTEM:
		return i == 0 ? "Edit/Chg" : i == 1 ? "Refresh" : "Close";
	case CAT_SERVICES:
		return i == 0 ? "Boot" : i == 1 ? "Run" : i == 2 ? "Refresh" : "Close";
	case CAT_POWER:
		return i == 0 ? "<" : i == 1 ? ">" : i == 2 ? "Run" : "Close";
	}
	return "Close";
}

static void draw_sidebar(void)
{
	int i;

	fill_rect(C_SIDE, 0, 0, LEFT_W, H);
	fill_rect(C_LINE, LEFT_W, 0, 1, H);

	for (i = 0; i < NCAT; i++) {
		int y = PAD + i * CAT_H;
		int active = (i == cur_cat);
		int fg = active ? C_SELFG : C_FG;

		if (active)
			fill_rect(pane == 0 ? C_SEL : C_DIM, 2, y, LEFT_W - 4, CAT_H - 4);
		draw_text(10, base_y(y, CAT_H - 4), LEFT_W - 6, fg, cat_names[i]);
	}

	/* Small hint at bottom of sidebar */
	draw_text(8, H - PAD - font->descent - font->height, LEFT_W - 4, C_DIM, "Tab:Pane");
	draw_text(8, H - PAD - font->descent, LEFT_W - 4, C_DIM, "Esc:Quit");
}

static void draw_header(void)
{
	char l1[128] = "", l2[128] = "";
	int c1 = C_FG;
	int x = rx() + PAD, xmax = W - PAD, y = PAD + font->ascent;

	if (cur_cat == CAT_WIFI) {
		if (wifi.message[0]) {
			snprintf(l1, sizeof(l1), "%s", wifi.message);
			c1 = C_BAD;
		} else if (!strcmp(wifi.st_name, "connected")) {
			snprintf(l1, sizeof(l1), "Connected: %s", wifi.st_ssid);
			c1 = C_GOOD;
		} else if (!strcmp(wifi.st_name, "connecting")) {
			snprintf(l1, sizeof(l1), "Connecting: %s", wifi.st_ssid);
		} else if (!strcmp(wifi.st_name, "dhcp")) {
			snprintf(l1, sizeof(l1), "DHCP: %s", wifi.st_ssid);
		} else if (!strcmp(wifi.st_name, "failed")) {
			snprintf(l1, sizeof(l1), "Failed: %s", wifi.st_ssid);
			c1 = C_BAD;
		} else if (!strcmp(wifi.st_name, "no-module")) {
			snprintf(l1, sizeof(l1), "No Wi-Fi module");
			c1 = C_BAD;
		} else {
			snprintf(l1, sizeof(l1), "Wi-Fi: Not connected");
		}
		if (!strcmp(wifi.st_name, "connected"))
			snprintf(l2, sizeof(l2), "%s  %d dBm", wifi.st_ip, wifi.st_rssi);
		else if (wifi.scanning)
			snprintf(l2, sizeof(l2), "Scanning...");
		else
			snprintf(l2, sizeof(l2), "%s", wifi.st_text);
	} else if (cur_cat == CAT_BT) {
		if (sys_st.bt_avail) {
			snprintf(l1, sizeof(l1), "Bluetooth hci0: %s",
				 sys_st.bt_up ? "ON" : "OFF");
			c1 = sys_st.bt_up ? C_GOOD : C_DIM;
			snprintf(l2, sizeof(l2), "%s",
				 sys_st.status[0] ? sys_st.status : sys_st.bt_addr);
		} else {
			snprintf(l1, sizeof(l1), "No Bluetooth adapter");
			c1 = C_BAD;
			snprintf(l2, sizeof(l2), "Check Stamp-AddOn C6");
		}
	} else if (cur_cat == CAT_POWER) {
		if (sys_st.pmic_avail) {
			snprintf(l1, sizeof(l1), "Power: %s", sys_pwr_src_name(sys_st.pwr_src));
			snprintf(l2, sizeof(l2), "VBAT:%dmV  VIN:%dmV  5V:%dmV",
				 sys_st.vbat_mv, sys_st.vin_mv, sys_st.v5inout_mv);
		} else {
			snprintf(l1, sizeof(l1), "Power & Sleep");
			snprintf(l2, sizeof(l2), "%s", sys_st.status[0] ? sys_st.status : "Light Sleep / Deep Sleep");
		}
		if (sys_st.status[0])
			snprintf(l2, sizeof(l2), "%s", sys_st.status);
	} else {
		snprintf(l1, sizeof(l1), "%s Settings", cat_names[cur_cat]);
		snprintf(l2, sizeof(l2), "%s",
			 sys_st.status[0] ? sys_st.status :
			 (cur_cat == CAT_SERVICES && sys_st.in_chroot ?
			  "Boot toggles (use console for live start/stop)" : "Tap or use keys"));
	}

	draw_text(x, y, xmax, c1, l1);
	draw_text(x, y + font->height, xmax, C_DIM, l2);
	fill_rect(C_LINE, rx(), list_y() - 1, rw(), 1);
}

static void draw_bar_row(int y, int sel, const char *label, int val, int maxv, const char *valstr)
{
	int x = rx() + PAD, fg = sel ? C_SELFG : C_FG, dim = sel ? C_SELFG : C_DIM;
	int bx, bw, fillw, tw;

	if (sel)
		fill_rect(C_SEL, rx(), y, rw(), ROW_H - 1);
	fill_rect(C_LINE, rx(), y + ROW_H - 1, rw(), 1);

	draw_text(x, base_y(y, ROW_H), x + 115, fg, label);
	tw = draw_text(0, 0, 10000, -1, valstr);
	draw_text(W - PAD - tw, base_y(y, ROW_H), W - PAD, dim, valstr);

	bx = x + 118;
	bw = (W - PAD - tw - 8) - bx;
	if (bw > 24 && maxv > 0) {
		fillw = (val * bw) / maxv;
		if (fillw < 0) fillw = 0;
		if (fillw > bw) fillw = bw;
		fill_rect(sel ? C_LINE : C_BARBG, bx, y + 12, bw, 12);
		fill_rect(sel ? C_SELFG : C_SEL, bx, y + 12, fillw, 12);
	}
}

static void draw_kv_row(int y, int sel, const char *k, const char *v, int vcol)
{
	int x = rx() + PAD, fg = sel ? C_SELFG : C_FG;
	int vc = sel ? C_SELFG : (vcol >= 0 ? vcol : C_DIM);
	int tw = draw_text(0, 0, 10000, -1, v);

	if (sel)
		fill_rect(C_SEL, rx(), y, rw(), ROW_H - 1);
	fill_rect(C_LINE, rx(), y + ROW_H - 1, rw(), 1);

	draw_text(x, base_y(y, ROW_H), W - PAD - tw - 8, fg, k);
	draw_text(W - PAD - tw, base_y(y, ROW_H), W - PAD, vc, v);
}

static void draw_wifi_list(void)
{
	int i, j, n = vis_rows(), y = list_y();
	int top = top_item[CAT_WIFI];

	if (wifi.sel >= 0 && wifi.sel < top)
		top = wifi.sel;
	if (wifi.sel >= top + n)
		top = wifi.sel - n + 1;
	if (top > wifi.nap - n)
		top = wifi.nap - n;
	if (top < 0)
		top = 0;
	top_item[CAT_WIFI] = top;

	for (i = top; i < wifi.nap && i < top + n; i++, y += ROW_H) {
		const struct wifi_ap *a = &wifi.aps[i];
		int s = (i == wifi.sel && pane == 1);
		int fg = s ? C_SELFG : C_FG, dim = s ? C_SELFG : C_DIM;
		int bars = a->rssi >= -60 ? 4 : a->rssi >= -70 ? 3 : a->rssi >= -80 ? 2 : 1;
		int xr = W - PAD, tw;
		int x0 = rx() + PAD;

		if (s)
			fill_rect(C_SEL, rx(), y, rw(), ROW_H - 1);
		fill_rect(C_LINE, rx(), y + ROW_H - 1, rw(), 1);

		for (j = 0; j < 4; j++)
			fill_rect(j < bars ? fg : C_LINE, x0 + j * 5, y + 23 - j * 4, 3, 4 + j * 4);

		tw = draw_text(0, 0, 10000, -1, wifi_auth_name(a->auth));
		draw_text(xr - tw, base_y(y, ROW_H), xr, dim, wifi_auth_name(a->auth));
		xr -= draw_text(0, 0, 10000, -1, "WPA2") + PAD;
		if (wifi_is_current(&wifi, a->ssid) || a->saved) {
			const char *t = wifi_is_current(&wifi, a->ssid) ? "*" : "svd";
			tw = draw_text(0, 0, 10000, -1, t);
			draw_text(xr - tw, base_y(y, ROW_H), xr, dim, t);
			xr -= tw + PAD;
		}
		draw_text(x0 + 26, base_y(y, ROW_H), xr, fg, a->ssid);
	}
	if (!wifi.nap && !wifi.scanning && wifi.fd >= 0)
		draw_text(rx() + PAD, base_y(y, ROW_H), W - PAD, C_DIM, "No networks found");
}

static int form_field_y(int idx)
{
	return list_y() + font->height + PAD + idx * (ROW_H + font->height + 2 * PAD);
}

static void draw_form_field(int idx, const char *label, const char *s, int edit)
{
	int y = form_field_y(idx), x0 = rx() + PAD, fw = rw() - 2 * PAD;
	int inner = fw - 2 * PAD, cx;

	draw_text(x0, y - 4 - font->descent, W - PAD, C_DIM, label);
	fill_rect(edit ? C_SEL : C_LINE, x0, y, fw, ROW_H);
	fill_rect(C_BG, x0 + 2, y + 2, fw - 4, ROW_H - 4);
	while (*s && draw_text(0, 0, 10000, -1, s) > inner)
		do { s++; } while ((*s & 0xc0) == 0x80);
	cx = draw_text(x0 + PAD, base_y(y, ROW_H), x0 + fw - PAD, C_FG, s);
	if (edit)
		fill_rect(C_FG, cx + 1, y + 8, 2, ROW_H - 16);
}

static void draw_form(void)
{
	char stars[65];

	if (form_mode == FORM_WIFI_PASS || form_mode == FORM_WIFI_OTHER) {
		memset(stars, '*', sizeof(stars));
		stars[strlen(f_val2)] = '\0';
		draw_form_field(0, "Network SSID", f_val1,
				form_mode == FORM_WIFI_OTHER && form_focus == 0);
		draw_form_field(1, form_mode == FORM_WIFI_OTHER ?
				"Password (empty: open)" : "Password",
				form_show ? f_val2 : stars, form_focus == 1);
	} else if (form_mode == FORM_HOSTNAME) {
		draw_form_field(0, "Hostname (a-z, 0-9, -)", f_val1, 1);
	} else if (form_mode == FORM_TIME) {
		draw_form_field(0, "UTC Time (YYYY-MM-DD HH:MM)", f_val1, 1);
	}
}

static void draw_cat_content(void)
{
	int n = vis_rows(), total = item_count(cur_cat);
	int sel = sel_item[cur_cat], top = top_item[cur_cat];
	int i, y = list_y();
	char buf1[64], buf2[64];

	if (form_mode != FORM_NONE) {
		draw_form();
		return;
	}
	if (cur_cat == CAT_WIFI) {
		draw_wifi_list();
		return;
	}

	if (sel >= total && total > 0)
		sel = sel_item[cur_cat] = total - 1;
	if (sel < top)
		top = sel;
	if (sel >= top + n)
		top = sel - n + 1;
	if (top > total - n)
		top = total - n;
	if (top < 0)
		top = 0;
	top_item[cur_cat] = top;

	for (i = top; i < total && i < top + n; i++, y += ROW_H) {
		int s = (i == sel && pane == 1);

		if (cur_cat == CAT_BT) {
			if (i == 0) {
				draw_kv_row(y, s, "Power",
					    !sys_st.bt_avail ? "N/A" :
					    sys_st.bt_up ? "ON" : "OFF",
					    sys_st.bt_up ? C_GOOD : C_DIM);
			} else if (i == 1) {
				draw_kv_row(y, s, "Scan BLE Devices", "[Scan]", C_SEL);
			} else {
				const struct bt_dev *d = &sys_st.bt_devs[i - 2];
				snprintf(buf1, sizeof(buf1), "%d dBm", d->rssi);
				draw_kv_row(y, s, d->name[0] ? d->name : d->addr, buf1,
					    d->rssi >= -65 ? C_GOOD : C_FG);
			}
		} else if (cur_cat == CAT_DISPLAY) {
			if (i == 0) {
				snprintf(buf1, sizeof(buf1), "%d%%", sys_st.bl_pct);
				draw_bar_row(y, s, "Backlight", sys_st.bl_pct, 100,
					     sys_st.bl_avail ? buf1 : "N/A");
			} else if (i == 1) {
				draw_kv_row(y, s, "X11 on Boot",
					    sys_st.x11_autostart ? "ON" : "OFF",
					    sys_st.x11_autostart ? C_GOOD : C_DIM);
			} else if (i == 2) {
				draw_kv_row(y, s, "X11 Session User", sys_st.x11_user, C_FG);
			} else {
				draw_kv_row(y, s, "Save Boot Defaults", "[Save]", C_SEL);
			}
		} else if (cur_cat == CAT_AUDIO) {
			if (i == 0) {
				snprintf(buf1, sizeof(buf1), "%d%%",
					 sys_st.dac_max > 0 ? sys_st.dac_vol * 100 / sys_st.dac_max : 0);
				draw_bar_row(y, s, "Speaker", sys_st.dac_vol, sys_st.dac_max,
					     sys_st.audio_avail ? buf1 : "N/A");
			} else if (i == 1) {
				snprintf(buf1, sizeof(buf1), "%d/%d", sys_st.mic1_gain, sys_st.mic1_max);
				draw_bar_row(y, s, "Mic 1 Gain", sys_st.mic1_gain, sys_st.mic1_max,
					     sys_st.audio_avail ? buf1 : "N/A");
			} else if (i == 2) {
				snprintf(buf1, sizeof(buf1), "%d/%d", sys_st.mic2_gain, sys_st.mic2_max);
				draw_bar_row(y, s, "Mic 2 Gain", sys_st.mic2_gain, sys_st.mic2_max,
					     sys_st.audio_avail ? buf1 : "N/A");
			} else {
				draw_kv_row(y, s, "Save Audio Defaults", "[Save]", C_SEL);
			}
		} else if (cur_cat == CAT_SYSTEM) {
			if (i == 0) {
				draw_kv_row(y, s, "Hostname", sys_st.hostname, C_FG);
			} else if (i == 1) {
				time_t now = time(NULL);
				struct tm tm;
				gmtime_r(&now, &tm);
				strftime(buf1, sizeof(buf1), "%Y-%m-%d %H:%M", &tm);
				draw_kv_row(y, s, "UTC Time", buf1, C_FG);
			} else if (i == 2) {
				draw_kv_row(y, s, "Timezone", sys_st.tz, C_FG);
			} else if (i == 3) {
				snprintf(buf1, sizeof(buf1), "%.1f / %.1f MB",
					 sys_st.mem_avail_kb / 1024.0,
					 sys_st.mem_total_kb / 1024.0);
				draw_kv_row(y, s, "RAM Free", buf1, C_DIM);
			} else if (i == 4) {
				snprintf(buf1, sizeof(buf1), "%ldh %ldm",
					 sys_st.uptime_sec / 3600,
					 (sys_st.uptime_sec % 3600) / 60);
				draw_kv_row(y, s, "Uptime", buf1, C_DIM);
			} else {
				if (sys_st.flash_free_kb >= 0)
					snprintf(buf1, sizeof(buf1), "flash:%ldK /data:%s",
						 sys_st.flash_free_kb,
						 sys_st.data_mounted ? "ok" : "no");
				else
					snprintf(buf1, sizeof(buf1), "/data:%s",
						 sys_st.data_mounted ? "ok" : "no");
				draw_kv_row(y, s, "Storage", buf1, C_DIM);
			}
		} else if (cur_cat == CAT_SERVICES) {
			const struct svc_entry *e = &sys_st.svcs[i];
			snprintf(buf1, sizeof(buf1), "%s  boot:%s",
				 e->running ? "RUN" : "stop",
				 e->enabled ? "ON" : "off");
			draw_kv_row(y, s, e->name, buf1, e->running ? C_GOOD : C_DIM);
		} else if (cur_cat == CAT_POWER) {
			if (i == 0) {
				if (sys_st.cpu_freq_avail)
					snprintf(buf1, sizeof(buf1), "%s (%d MHz)",
						 sys_st.cpu_gov, sys_st.cpu_cur_mhz);
				else
					snprintf(buf1, sizeof(buf1), "N/A");
				draw_kv_row(y, s, "CPU Governor", buf1, C_FG);
			} else if (i == 1) {
				sys_fmt_duration(sys_st.sleep1_sec, buf1, sizeof(buf1));
				draw_kv_row(y, s, "Light Sleep", buf1, C_FG);
			} else if (i == 2) {
				sys_fmt_duration(sys_st.sleep2_sec, buf1, sizeof(buf1));
				draw_kv_row(y, s, "Deep Sleep", buf1, C_FG);
			} else if (i == 3) {
				draw_kv_row(y, s, "Sleep on USB",
					    sys_st.sleep_on_usb ? "Allow" : "Keep Awake",
					    sys_st.sleep_on_usb ? C_BAD : C_GOOD);
			} else if (i == 4) {
				if (sys_st.wake_rtc_min > 0)
					snprintf(buf1, sizeof(buf1), "%dm", sys_st.wake_rtc_min);
				else
					snprintf(buf1, sizeof(buf1), "Off");
				draw_kv_row(y, s, "RTC Wake Timer", buf1, C_FG);
			} else if (i == 5) {
				draw_kv_row(y, s, "Sleep Now", "[Light Sleep]", C_SEL);
			} else if (i == 6) {
				snprintf(buf2, sizeof(buf2), "%s",
					 confirm_power == 6 ? "Confirm Deep Sleep?" : "[Deep Sleep]");
				draw_kv_row(y, s, "Deep Sleep Now", buf2,
					    confirm_power == 6 ? C_BAD : C_SEL);
			} else if (i == 7) {
				draw_kv_row(y, s, "Reboot System",
					    confirm_power == 7 ? "Confirm Reboot?" : "[Reboot]",
					    C_BAD);
			} else {
				draw_kv_row(y, s, "Power Off",
					    confirm_power == 8 ? "Confirm Off?" : "[Power Off]",
					    C_BAD);
			}
		}
	}
}

static void draw_buttons(void)
{
	int i, n = nbuttons(), y = H - BTN_H - PAD;
	int w = (rw() - PAD * (n + 1)) / n;

	for (i = 0; i < n; i++) {
		int x = rx() + PAD + i * (w + PAD);
		const char *lbl = button_label(i);
		int tw = draw_text(0, 0, 10000, -1, lbl);
		int primary = (i == 0 && (cur_cat == CAT_WIFI || form_mode != FORM_NONE));

		fill_rect(primary ? C_SEL : C_BTN, x, y, w, BTN_H);
		draw_text(x + (w - tw) / 2, base_y(y, BTN_H), x + w,
			  primary ? C_SELFG : C_FG, lbl);
	}
}

static void draw(void)
{
	fill_rect(C_BG, 0, 0, W, H);
	draw_sidebar();
	draw_header();
	draw_cat_content();
	draw_buttons();
	XCopyArea(dpy, buf, win, gc, 0, 0, (unsigned)W, (unsigned)H, 0, 0);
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
			snprintf(wifi.message, sizeof(wifi.message), "Enter network name");
			form_focus = 0;
		} else if (n < 8 && (n || form_mode == FORM_WIFI_PASS)) {
			snprintf(wifi.message, sizeof(wifi.message), "Password needs >= 8 chars");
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
		if (sel == 0)
			sys_set_backlight_pct(&sys_st, sys_st.bl_pct + dir * 10);
		else if (sel == 1)
			sys_set_x11_autostart(&sys_st, !sys_st.x11_autostart);
		else if (sel == 2)
			sys_toggle_x11_user(&sys_st);
	} else if (cur_cat == CAT_AUDIO) {
		if (sel == 0)
			sys_set_dac_vol(&sys_st, sys_st.dac_vol + dir * 13);
		else if (sel == 1)
			sys_set_mic1_gain(&sys_st, sys_st.mic1_gain + dir);
		else if (sel == 2)
			sys_set_mic2_gain(&sys_st, sys_st.mic2_gain + dir);
	} else if (cur_cat == CAT_SYSTEM) {
		if (sel == 2)
			sys_cycle_tz(&sys_st, dir);
	} else if (cur_cat == CAT_POWER) {
		if (sel == 0 && sys_st.cpu_freq_avail)
			sys_cycle_cpu_gov(&sys_st, dir);
		else if (sel == 1)
			sys_cycle_sleep1(&sys_st, dir);
		else if (sel == 2)
			sys_cycle_sleep2(&sys_st, dir);
		else if (sel == 3)
			sys_toggle_sleep_on_usb(&sys_st);
		else if (sel == 4)
			sys_cycle_wake_rtc(&sys_st, dir);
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
			snprintf(wifi.message, sizeof(wifi.message), "Unsupported network type");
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
			draw();
			sys_bt_scan(&sys_st);
		} else if (sel >= 2 && sel - 2 < sys_st.nbt_devs) {
			const struct bt_dev *d = &sys_st.bt_devs[sel - 2];
			snprintf(sys_st.status, sizeof(sys_st.status), "%s (%s %d dBm)",
				 d->addr, d->addr_type ? "Random" : "Public", d->rssi);
		}
	} else if (cur_cat == CAT_DISPLAY) {
		if (sel == 0)
			sys_set_backlight_pct(&sys_st, sys_st.bl_pct >= 100 ? 10 : sys_st.bl_pct + 10);
		else if (sel == 1)
			sys_set_x11_autostart(&sys_st, !sys_st.x11_autostart);
		else if (sel == 2)
			sys_toggle_x11_user(&sys_st);
		else if (sel == 3)
			sys_save_display_defaults(&sys_st);
	} else if (cur_cat == CAT_AUDIO) {
		if (sel == 3)
			sys_save_audio_defaults(&sys_st);
		else
			adjust_item(+1);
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
		} else if (sel == 6 || sel == 7 || sel == 8) {
			if (confirm_power == sel) {
				const char *act = sel == 6 ? "standby" : sel == 7 ? "reboot" : "poweroff";
				confirm_power = 0;
				sys_trigger_power(&sys_st, act);
			} else {
				confirm_power = sel;
				snprintf(sys_st.status, sizeof(sys_st.status),
					 "Tap/Enter again to confirm");
			}
		}
	}
}

static int press_button(int i)
{
	if (form_mode == FORM_WIFI_PASS || form_mode == FORM_WIFI_OTHER) {
		if (i == 0) form_submit();
		else if (i == 1) form_show = !form_show;
		else form_close();
		return 1;
	}
	if (form_mode != FORM_NONE) {
		if (i == 0) form_submit();
		else form_close();
		return 1;
	}

	switch (cur_cat) {
	case CAT_WIFI:
		if (i == 0) activate_item();
		else if (i == 1) wifi_cmd(&wifi, "scan", NULL, NULL);
		else if (i == 2) {
			if (wifi.sel >= 0 && wifi.sel < wifi.nap && wifi.aps[wifi.sel].saved)
				wifi_cmd(&wifi, "forget", wifi.aps[wifi.sel].ssid, NULL);
			else
				form_open_wifi(NULL);
		} else return 0;
		break;
	case CAT_BT:
		if (i == 0 && sys_st.bt_avail) sys_bt_set_power(&sys_st, !sys_st.bt_up);
		else if (i == 1 && sys_st.bt_avail) {
			snprintf(sys_st.status, sizeof(sys_st.status), "Scanning BLE (3s)...");
			draw();
			sys_bt_scan(&sys_st);
		} else return 0;
		break;
	case CAT_DISPLAY:
		if (i == 0) adjust_item(-1);
		else if (i == 1) adjust_item(+1);
		else if (i == 2) activate_item();
		else return 0;
		break;
	case CAT_AUDIO:
		if (i == 0) adjust_item(-1);
		else if (i == 1) adjust_item(+1);
		else if (i == 2) sys_save_audio_defaults(&sys_st);
		else return 0;
		break;
	case CAT_SYSTEM:
		if (i == 0) activate_item();
		else if (i == 1) { sys_refresh(&sys_st); snprintf(sys_st.status, sizeof(sys_st.status), "Refreshed"); }
		else return 0;
		break;
	case CAT_SERVICES:
		if (i == 0) sys_svc_toggle_boot(&sys_st, sel_item[CAT_SERVICES]);
		else if (i == 1) sys_svc_toggle_run(&sys_st, sel_item[CAT_SERVICES]);
		else if (i == 2) { sys_refresh(&sys_st); snprintf(sys_st.status, sizeof(sys_st.status), "Refreshed"); }
		else return 0;
		break;
	case CAT_POWER:
		if (i == 0) adjust_item(-1);
		else if (i == 1) adjust_item(+1);
		else if (i == 2) activate_item();
		else return 0;
		break;
	}
	return 1;
}

static void select_category(int cat)
{
	if (cat < 0 || cat >= NCAT)
		return;
	if (form_mode != FORM_NONE)
		form_close();
	confirm_power = 0;
	cur_cat = cat;
	sys_st.status[0] = '\0';
	if (cat != CAT_WIFI)
		sys_refresh(&sys_st);
}

static int handle_click(int x, int y)
{
	if (x < LEFT_W) {
		int c = (y - PAD) / CAT_H;
		if (c >= 0 && c < NCAT) {
			select_category(c);
			pane = 1;
		}
		return 1;
	}

	pane = 1;
	if (y >= H - BTN_H - PAD) {
		int n = nbuttons();
		int i = (x - rx() - PAD / 2) * n / (rw() - PAD);
		if (i < 0) i = 0;
		if (i >= n) i = n - 1;
		return press_button(i);
	}

	if (form_mode != FORM_NONE) {
		if (form_mode == FORM_WIFI_OTHER && y < form_field_y(1) - font->height)
			form_focus = 0;
		else if (form_mode == FORM_WIFI_PASS || form_mode == FORM_WIFI_OTHER)
			form_focus = 1;
		return 1;
	}

	if (y >= list_y()) {
		int idx = (y - list_y()) / ROW_H;
		int total = item_count(cur_cat);
		int target = top_item[cur_cat] + idx;

		if (idx >= 0 && idx < vis_rows() && target < total) {
			if (cur_cat == CAT_WIFI) {
				wifi.sel = target;
			} else {
				int prev = sel_item[cur_cat];
				sel_item[cur_cat] = target;
				if (prev == target)
					activate_item();
				else
					confirm_power = 0;
			}
		}
	}
	return 1;
}

static void form_type(const char *s, int n)
{
	char *f = (form_focus == 1) ? f_val2 : f_val1;
	size_t max = (form_focus == 1) ? 64 : (form_mode == FORM_WIFI_OTHER ? 32 : 48);
	size_t l = strlen(f);

	while (n-- > 0) {
		if ((unsigned char)*s >= ' ' && *s != 127 && l < max)
			f[l++] = *s;
		s++;
	}
	f[l] = '\0';
}

static void form_backspace(void)
{
	char *f = (form_focus == 1) ? f_val2 : f_val1;
	size_t l = strlen(f);

	while (l && (f[l - 1] & 0xc0) == 0x80)
		l--;
	f[l ? l - 1 : 0] = '\0';
}

static int handle_key(XKeyEvent *e)
{
	char s[16];
	KeySym k;
	int n = XLookupString(e, s, sizeof(s), &k, NULL);

	if (form_mode != FORM_NONE) {
		if (k == XK_Return || k == XK_KP_Enter) {
			if (form_mode == FORM_WIFI_OTHER && form_focus == 0) {
				form_focus = 1;
				return 1;
			}
			form_submit();
		} else if (k == XK_Escape) {
			form_close();
		} else if (k == XK_BackSpace || k == XK_Delete) {
			form_backspace();
		} else if (k == XK_Tab || k == XK_Up || k == XK_Down) {
			if (form_mode == FORM_WIFI_OTHER)
				form_focus = !form_focus;
		} else if (!(e->state & (ControlMask | Mod1Mask))) {
			form_type(s, n);
		}
		return 1;
	}

	if (k == XK_Escape || k == XK_q)
		return 0;
	if (k == XK_Tab) {
		pane = !pane;
		return 1;
	}
	if (k >= XK_1 && k <= XK_7 && !(e->state & (ControlMask | Mod1Mask))) {
		select_category((int)(k - XK_1));
		pane = 1;
		return 1;
	}

	if (pane == 0) {
		if (k == XK_Up || k == XK_k)
			select_category(cur_cat > 0 ? cur_cat - 1 : NCAT - 1);
		else if (k == XK_Down || k == XK_j)
			select_category((cur_cat + 1) % NCAT);
		else if (k == XK_Right || k == XK_l || k == XK_Return || k == XK_KP_Enter)
			pane = 1;
		return 1;
	}

	switch (k) {
	case XK_Up: case XK_k:
		confirm_power = 0;
		if (cur_cat == CAT_WIFI) {
			if (wifi.sel > 0) wifi.sel--;
		} else if (sel_item[cur_cat] > 0) {
			sel_item[cur_cat]--;
		}
		break;
	case XK_Down: case XK_j:
		confirm_power = 0;
		if (cur_cat == CAT_WIFI) {
			if (wifi.sel < wifi.nap - 1) wifi.sel++;
		} else if (sel_item[cur_cat] < item_count(cur_cat) - 1) {
			sel_item[cur_cat]++;
		}
		break;
	case XK_Left: case XK_h:
		if (cur_cat == CAT_WIFI)
			pane = 0;
		else
			adjust_item(-1);
		break;
	case XK_Right: case XK_l:
		adjust_item(+1);
		break;
	case XK_Return: case XK_KP_Enter:
		activate_item();
		break;
	case XK_s: case XK_r:
		if (cur_cat == CAT_WIFI)
			wifi_cmd(&wifi, "scan", NULL, NULL);
		else
			sys_refresh(&sys_st);
		break;
	case XK_o:
		if (cur_cat == CAT_WIFI)
			form_open_wifi(NULL);
		break;
	case XK_f:
		if (cur_cat == CAT_WIFI && wifi.sel >= 0 && wifi.sel < wifi.nap &&
		    wifi.aps[wifi.sel].saved)
			wifi_cmd(&wifi, "forget", wifi.aps[wifi.sel].ssid, NULL);
		break;
	}
	return 1;
}

static void resize(int w, int h)
{
	if (buf && w == W && h == H)
		return;
	W = w;
	H = h;
	if (buf)
		XFreePixmap(dpy, buf);
	buf = XCreatePixmap(dpy, win, (unsigned)W, (unsigned)H,
			    (unsigned)DefaultDepth(dpy, DefaultScreen(dpy)));
	if (xd)
		XftDrawChange(xd, buf);
	else
		xd = XftDrawCreate(dpy, buf, DefaultVisual(dpy, DefaultScreen(dpy)),
				   DefaultColormap(dpy, DefaultScreen(dpy)));
}

int main(int argc, char **argv)
{
	Atom del, type, dialog;
	XClassHint cls = { (char *)"config-x11", (char *)"ConfigX11" };
	int scr, i, run = 1, dirty, lockfd;
	XEvent e;

	lockfd = open("/tmp/.config-x11.lock", O_CREAT | O_RDWR | O_CLOEXEC, 0600);
	if (lockfd >= 0 && flock(lockfd, LOCK_EX | LOCK_NB) < 0) {
		close(lockfd);
		return 0; /* already running */
	}

	for (i = 1; i + 1 < argc; i++) {
		if (!strcmp(argv[i], "--category")) {
			int c;
			for (c = 0; c < NCAT; c++)
				if (!strcasecmp(argv[i + 1], cat_names[c]) ||
				    (!strcasecmp(argv[i + 1], "wifi") && c == CAT_WIFI))
					cur_cat = c;
		}
	}

	dpy = XOpenDisplay(NULL);
	if (!dpy) {
		fprintf(stderr, "config-x11: cannot open display\n");
		return 1;
	}
	scr = DefaultScreen(dpy);
	font = XftFontOpenName(dpy, scr, "DejaVu Sans Mono:pixelsize=14");
	if (!font) {
		fprintf(stderr, "config-x11: cannot load font\n");
		return 1;
	}
	for (i = 0; i < NCOL; i++)
		XftColorAllocName(dpy, DefaultVisual(dpy, scr), DefaultColormap(dpy, scr),
				  col_name[i], &col[i]);

	win = XCreateSimpleWindow(dpy, RootWindow(dpy, scr), 8, 26,
				  (unsigned)W, (unsigned)H, 1,
				  col[C_SEL].pixel, col[C_BG].pixel);
	XSetWindowBackgroundPixmap(dpy, win, None);
	XStoreName(dpy, win, "CoreP4X Config");
	XSetClassHint(dpy, win, &cls);
	type = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
	dialog = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DIALOG", False);
	XChangeProperty(dpy, win, type, XA_ATOM, 32, PropModeReplace,
			(unsigned char *)&dialog, 1);
	del = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
	XSetWMProtocols(dpy, win, &del, 1);
	XSelectInput(dpy, win, ExposureMask | KeyPressMask | ButtonPressMask | StructureNotifyMask);
	gc = XCreateGC(dpy, win, 0, NULL);
	XSetGraphicsExposures(dpy, gc, False);
	resize(W, H);
	XMapRaised(dpy, win);

	wifi_init(&wifi);
	wifi_open(&wifi);
	sys_init(&sys_st);

	while (run) {
		struct pollfd p[2] = {
			{ .fd = ConnectionNumber(dpy), .events = POLLIN },
			{ .fd = wifi.fd, .events = POLLIN },
		};
		int tmo;

		dirty = 0;
		while (run && XPending(dpy)) {
			XNextEvent(dpy, &e);
			dirty = 1;
			switch (e.type) {
			case ConfigureNotify:
				resize(e.xconfigure.width, e.xconfigure.height);
				break;
			case ButtonPress:
				if (e.xbutton.button == Button1)
					run = handle_click(e.xbutton.x, e.xbutton.y);
				else if (e.xbutton.button == Button4) {
					if (cur_cat == CAT_WIFI && wifi.sel > 0) wifi.sel--;
					else if (cur_cat != CAT_WIFI && sel_item[cur_cat] > 0) sel_item[cur_cat]--;
				} else if (e.xbutton.button == Button5) {
					if (cur_cat == CAT_WIFI && wifi.sel < wifi.nap - 1) wifi.sel++;
					else if (cur_cat != CAT_WIFI && sel_item[cur_cat] < item_count(cur_cat) - 1) sel_item[cur_cat]++;
				}
				break;
			case KeyPress:
				run = handle_key(&e.xkey);
				break;
			case ClientMessage:
				run = (Atom)e.xclient.data.l[0] != del;
				break;
			}
		}
		if (!run)
			break;
		if (dirty)
			draw();
		XFlush(dpy);
		if (XPending(dpy))
			continue;

		p[1].fd = wifi.fd;
		tmo = (wifi.fd < 0) ? 2000 : 3000;
		i = poll(p, 2, tmo);
		if (i == 0) {
			if (wifi.fd < 0)
				wifi_open(&wifi);
			else if (!strcmp(wifi.st_name, "connected"))
				wifi_cmd(&wifi, "status", NULL, NULL);
			if (cur_cat == CAT_SYSTEM || cur_cat == CAT_POWER)
				sys_refresh(&sys_st);
			draw();
		} else if (i > 0 && (p[1].revents & (POLLIN | POLLHUP | POLLERR)) && wifi.fd >= 0) {
			if (wifi_read(&wifi))
				draw();
		}
	}

	wifi_close(&wifi);
	XCloseDisplay(dpy);
	return 0;
}
