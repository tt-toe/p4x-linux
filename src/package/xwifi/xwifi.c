// SPDX-License-Identifier: GPL-2.0-only
/*
 * xwifi - choose a Wi-Fi network. A front end of wifid (package/wifid), for
 * the 480x480 touchscreen and the keyboard. Plain Xlib + Xft.
 */
#include <X11/Xatom.h>
#include <X11/Xft/Xft.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <errno.h>
#include <poll.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define MAX_AP 24
#define ROW 36
#define BTN 44
#define PAD 8
#define LEN(a) ((int)(sizeof(a) / sizeof((a)[0])))

struct ap {
	char ssid[33];
	int rssi, auth, channel, saved;
};

enum { C_BG, C_FG, C_DIM, C_SEL, C_SELFG, C_BTN, C_LINE, C_GOOD, C_BAD, NCOL };
static const char *const col_name[NCOL] = {
	"#f4f4f4", "#101010", "#707070", "#1c5fa8", "#ffffff", "#d8dde3",
	"#b0b6bd", "#187a30", "#b02020",
};

static Display *dpy;
static Window win;
static Pixmap buf;
static GC gc;
static XftDraw *xd;
static XftFont *font, *font2;
static XftColor col[NCOL];
static int W = 456, H = 432;

static struct ap aps[MAX_AP], newap[MAX_AP];
static int nap, nnew, sel = -1, top, scanning;
static char st_name[20] = "", st_ssid[33], st_ip[32], st_text[64], message[80];
static int st_rssi;
static char bad_ssid[33]; /* its saved password did not work */

/* The form for a password, or a name and a password. */
static int form, form_other, show, focus;
static char f_ssid[33], f_pass[65];

static int fd = -1;
static char rx[2048];
static size_t nrx;

/* ---- wifid ---- */

static void esc(char *o, const char *s)
{
	for (; *s; s++) {
		unsigned char c = *s;

		if (c <= ' ' || c == '%' || c == 127)
			o += sprintf(o, "%%%02X", c);
		else
			*o++ = c;
	}
	*o = 0;
}

static void unesc(char *s)
{
	char *o = s;
	unsigned int v;

	for (; *s; s++) {
		if (*s == '%' && s[1] && s[2] && sscanf(s + 1, "%2x", &v) == 1 && v) {
			*o++ = v;
			s += 2;
		} else {
			*o++ = *s;
		}
	}
	*o = 0;
}

static void cmd(const char *c, const char *a, const char *b)
{
	char l[400], ea[100] = "", eb[200] = "";
	int n;

	if (a)
		esc(ea, a);
	if (b)
		esc(eb, b);
	n = snprintf(l, sizeof(l), "%s%s%s%s%s\n", c, a ? "\t" : "", ea, b ? "\t" : "", eb);
	if (fd >= 0 && send(fd, l, n, MSG_NOSIGNAL) != n) {
		close(fd);
		fd = -1;
	}
}

static void wifid_open(void)
{
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	static const char name[] = "corep4x-wifi"; /* abstract */

	fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	memcpy(a.sun_path + 1, name, sizeof(name) - 1);
	if (connect(fd, (void *)&a, offsetof(struct sockaddr_un, sun_path) + sizeof(name))) {
		close(fd);
		fd = -1;
		snprintf(message, sizeof(message), "wifid is not running");
		return;
	}
	nrx = 0;
	message[0] = 0;
	cmd("status", NULL, NULL);
	cmd("results", NULL, NULL);
	cmd("scan", NULL, NULL);
}

static void set(char *d, size_t max, const char *s)
{
	snprintf(d, max, "%s", s);
}

static void line(char *l)
{
	char *f[6], *e, keep[33] = "";
	int i;

	for (i = 0; i < 6; i++) {
		f[i] = l ? l : (char *)"";
		e = l ? strchr(l, '\t') : NULL;
		if (e)
			*e++ = 0;
		l = e;
	}
	for (i = 1; i < 6; i++)
		if (f[i][0])
			unesc(f[i]);
	if (!strcmp(f[0], "state")) {
		set(st_name, sizeof(st_name), f[1]);
		set(st_ssid, sizeof(st_ssid), f[2]);
		set(st_ip, sizeof(st_ip), f[3]);
		st_rssi = atoi(f[4]);
		set(st_text, sizeof(st_text), f[5]);
		message[0] = 0;
		if (strstr(st_text, "password"))
			set(bad_ssid, sizeof(bad_ssid), st_ssid);
		else if (!strcmp(st_name, "connected"))
			bad_ssid[0] = 0;
	} else if (!strcmp(f[0], "scanning")) {
		scanning = 1;
	} else if (!strcmp(f[0], "scan-begin")) {
		nnew = 0;
	} else if (!strcmp(f[0], "ap") && nnew < MAX_AP) {
		struct ap *a = &newap[nnew++];

		set(a->ssid, sizeof(a->ssid), f[1]);
		a->rssi = atoi(f[2]);
		a->auth = atoi(f[3]);
		a->channel = atoi(f[4]);
		a->saved = atoi(f[5]);
	} else if (!strcmp(f[0], "scan-end")) {
		/* Keep the selection on the same network. */
		if (sel >= 0)
			set(keep, sizeof(keep), aps[sel].ssid);
		memcpy(aps, newap, sizeof(aps));
		nap = nnew;
		sel = -1;
		for (i = 0; i < nap; i++)
			if (keep[0] && !strcmp(aps[i].ssid, keep))
				sel = i;
		if (sel < 0 && nap)
			sel = 0;
		scanning = 0;
	} else if (!strcmp(f[0], "error")) {
		set(message, sizeof(message), f[1]);
		scanning = 0;
	}
}

static void wifid_read(void)
{
	ssize_t n = recv(fd, rx + nrx, sizeof(rx) - 1 - nrx, MSG_DONTWAIT);
	char *e;

	if (n < 0 && (errno == EAGAIN || errno == EINTR))
		return;
	if (n <= 0 || nrx + n >= sizeof(rx) - 1) {
		close(fd);
		fd = -1;
		scanning = 0;
		set(message, sizeof(message), "wifid has stopped");
		return;
	}
	nrx += n;
	rx[nrx] = 0;
	while ((e = strchr(rx, '\n'))) {
		*e++ = 0;
		line(rx);
		nrx -= e - rx;
		memmove(rx, e, nrx + 1);
	}
}

/* ---- drawing ---- */

/* Draw (or with c < 0 only measure) UTF-8 text, cut at xmax. */
static int text(int x, int y, int xmax, int c, const char *s)
{
	int left = strlen(s), n;
	FcChar32 u;
	XGlyphInfo g;
	XftFont *f;

	while (left > 0) {
		n = FcUtf8ToUcs4((const FcChar8 *)s, &u, left);
		if (n <= 0) { /* not UTF-8 */
			n = 1;
			u = '?';
		}
		f = font;
		if (!XftCharExists(dpy, font, u)) {
			if (!font2)
				font2 = XftFontOpenName(dpy, DefaultScreen(dpy), ":lang=ja:pixelsize=18");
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

static void rect(int c, int x, int y, int w, int h)
{
	XSetForeground(dpy, gc, col[c].pixel);
	XFillRectangle(dpy, buf, gc, x, y, w, h);
}

static int base(int y, int h)
{
	return y + (h + font->ascent - font->descent) / 2;
}

static int is_open(int auth)
{
	return auth == 0 || auth == 9; /* OWE needs no password either */
}

static const char *auth_name(int a)
{
	static const char *const n[] = {
		"open", "WEP", "WPA", "WPA2", "WPA2", "802.1X", "WPA3", "WPA3",
	};

	return a >= 0 && a < LEN(n) ? n[a] : a == 9 ? "open" : "other";
}

static int busy(void)
{
	return !strcmp(st_name, "connecting") || !strcmp(st_name, "dhcp");
}

static int is_current(const char *ssid)
{
	return (busy() || !strcmp(st_name, "connected")) && !strcmp(st_ssid, ssid);
}

static const char *button(int i)
{
	if (form)
		return i == 0 ? "Connect" : i == 1 ? (show ? "Hide" : "Show") :
		       i == 2 ? "Cancel" : NULL;
	switch (i) {
	case 0: return sel >= 0 && is_current(aps[sel].ssid) ? "Discon." : "Connect";
	case 1: return "Scan";
	case 2: return sel >= 0 && aps[sel].saved ? "Forget" : "Other";
	case 3: return "Close";
	}
	return NULL;
}

static int nbuttons(void)
{
	return form ? 3 : 4;
}

static void draw_buttons(void)
{
	int i, n = nbuttons(), w = (W - PAD * (n + 1)) / n, y = H - BTN - PAD;

	for (i = 0; i < n; i++) {
		int x = PAD + i * (w + PAD), tw = text(0, 0, 10000, -1, button(i));

		rect(i ? C_BTN : C_SEL, x, y, w, BTN);
		text(x + (w - tw) / 2, base(y, BTN), x + w, i ? C_FG : C_SELFG, button(i));
	}
}

static int list_y(void)
{
	return PAD + 2 * font->height + PAD;
}

static int rows(void)
{
	int n = (H - BTN - 2 * PAD - list_y()) / ROW;

	return n < 1 ? 1 : n;
}

static void draw_status(void)
{
	char l[160];
	int c = C_FG, y = PAD + font->ascent;

	if (message[0]) {
		snprintf(l, sizeof(l), "%s", message);
		c = C_BAD;
	} else if (!strcmp(st_name, "connected")) {
		snprintf(l, sizeof(l), "Connected: %s", st_ssid);
		c = C_GOOD;
	} else if (!strcmp(st_name, "connecting")) {
		snprintf(l, sizeof(l), "Connecting: %s", st_ssid);
	} else if (!strcmp(st_name, "dhcp")) {
		snprintf(l, sizeof(l), "Getting an address: %s", st_ssid);
	} else if (!strcmp(st_name, "failed")) {
		snprintf(l, sizeof(l), "Failed: %s", st_ssid);
		c = C_BAD;
	} else if (!strcmp(st_name, "no-module")) {
		snprintf(l, sizeof(l), "No Wi-Fi module");
		c = C_BAD;
	} else {
		snprintf(l, sizeof(l), "%s", st_name[0] ? "Not connected" : "");
	}
	text(PAD, y, W - PAD, c, l);
	if (!strcmp(st_name, "connected"))
		snprintf(l, sizeof(l), "%s  %d dBm", st_ip, st_rssi);
	else if (scanning)
		snprintf(l, sizeof(l), "Scanning...");
	else
		snprintf(l, sizeof(l), "%s", st_text);
	text(PAD, y + font->height, W - PAD, C_DIM, l);
}

static void draw_list(void)
{
	int i, j, n = rows(), y = list_y();

	if (sel >= 0 && sel < top)
		top = sel;
	if (sel >= top + n)
		top = sel - n + 1;
	if (top > nap - n)
		top = nap - n;
	if (top < 0)
		top = 0;
	rect(C_LINE, 0, y - 1, W, 1);
	for (i = top; i < nap && i < top + n; i++, y += ROW) {
		const struct ap *a = &aps[i];
		int s = i == sel, fg = s ? C_SELFG : C_FG, dim = s ? C_SELFG : C_DIM;
		int bars = a->rssi >= -60 ? 4 : a->rssi >= -70 ? 3 : a->rssi >= -80 ? 2 : 1;
		int xr = W - PAD, tw;

		if (s)
			rect(C_SEL, 0, y, W, ROW - 1);
		rect(C_LINE, 0, y + ROW - 1, W, 1);
		for (j = 0; j < 4; j++)
			rect(j < bars ? fg : C_LINE, PAD + j * 6, y + 24 - j * 5, 4, 4 + j * 5);
		tw = text(0, 0, 10000, -1, auth_name(a->auth));
		text(xr - tw, base(y, ROW), xr, dim, auth_name(a->auth));
		xr -= text(0, 0, 10000, -1, "802.1X") + PAD;
		if (is_current(a->ssid) || a->saved) {
			const char *t = is_current(a->ssid) ? "*" : "saved";

			tw = text(0, 0, 10000, -1, t);
			text(xr - tw, base(y, ROW), xr, dim, t);
			xr -= tw + PAD;
		}
		text(PAD + 32, base(y, ROW), xr, fg, a->ssid);
	}
	if (!nap && !scanning && fd >= 0)
		text(PAD, base(y, ROW), W, C_DIM, "No networks found");
}

static int field_y(int i)
{
	return list_y() + font->height + PAD + i * (ROW + font->height + 2 * PAD);
}

static void draw_field(int i, const char *label, const char *s, int edit)
{
	int y = field_y(i), x, w = W - 4 * PAD;

	text(PAD, y - PAD / 2 - font->descent, W, C_DIM, label);
	rect(edit ? C_SEL : C_LINE, PAD, y, W - 2 * PAD, ROW);
	rect(C_BG, PAD + 2, y + 2, W - 2 * PAD - 4, ROW - 4);
	/* Show the end of a long text. */
	while (*s && text(0, 0, 10000, -1, s) > w)
		do
			s++;
		while ((*s & 0xc0) == 0x80);
	x = text(2 * PAD, base(y, ROW), W - 2 * PAD, C_FG, s);
	if (edit)
		rect(C_FG, x + 1, y + 8, 2, ROW - 16);
}

static void draw(void)
{
	char stars[65];

	rect(C_BG, 0, 0, W, H);
	draw_status();
	if (form) {
		memset(stars, '*', sizeof(stars));
		stars[strlen(f_pass)] = 0;
		draw_field(0, "Network", f_ssid, form_other && focus == 0);
		draw_field(1, form_other ? "Password (empty: open network)" : "Password",
			   show ? f_pass : stars, focus == 1);
	} else {
		draw_list();
	}
	draw_buttons();
	XCopyArea(dpy, buf, win, gc, 0, 0, W, H, 0, 0);
}

/* ---- actions ---- */

static void form_open(const char *ssid)
{
	form = 1;
	form_other = !ssid;
	focus = ssid ? 1 : 0;
	show = 0;
	set(f_ssid, sizeof(f_ssid), ssid ? ssid : "");
	f_pass[0] = 0;
	message[0] = 0;
}

static void form_close(void)
{
	form = 0;
	memset(f_pass, 0, sizeof(f_pass));
}

static void do_connect(void)
{
	const struct ap *a;

	if (form) {
		size_t n = strlen(f_pass);

		if (!f_ssid[0]) {
			set(message, sizeof(message), "Enter the network name");
			focus = 0;
		} else if (n < 8 && (n || !form_other)) {
			set(message, sizeof(message), "A password has 8 characters or more");
			focus = 1;
		} else {
			cmd("connect", f_ssid, f_pass);
			bad_ssid[0] = 0;
			form_close();
		}
		return;
	}
	if (sel < 0)
		return;
	a = &aps[sel];
	if (is_current(a->ssid))
		cmd("disconnect", NULL, NULL);
	else if (a->auth == 5 || a->auth == 1)
		set(message, sizeof(message), "This kind of network is not supported");
	else if (is_open(a->auth))
		cmd("connect", a->ssid, "");
	else if (a->saved && strcmp(a->ssid, bad_ssid))
		cmd("connect", a->ssid, NULL);
	else
		form_open(a->ssid);
}

static int press(int i) /* returns 0 to quit */
{
	if (i == 0) {
		do_connect();
	} else if (form) {
		if (i == 1)
			show = !show;
		else
			form_close();
	} else if (i == 1) {
		cmd("scan", NULL, NULL);
	} else if (i == 2) {
		if (sel >= 0 && aps[sel].saved)
			cmd("forget", aps[sel].ssid, NULL);
		else
			form_open(NULL);
	} else {
		return 0;
	}
	return 1;
}

static int click(int x, int y)
{
	int n = nbuttons(), i;

	if (y >= H - BTN - PAD) {
		i = (x - PAD / 2) * n / (W - PAD);
		return press(i < 0 ? 0 : i >= n ? n - 1 : i);
	}
	if (form) {
		if (form_other && y < field_y(1) - font->height)
			focus = 0;
		else
			focus = 1;
		return 1;
	}
	i = y - list_y();
	if (i >= 0 && i / ROW < rows() && top + i / ROW < nap)
		sel = top + i / ROW;
	return 1;
}

static void type_text(const char *s, int n)
{
	char *f = focus ? f_pass : f_ssid;
	size_t max = focus ? 64 : 32, l = strlen(f);

	while (n-- > 0) {
		if ((unsigned char)*s >= ' ' && *s != 127 && l < max)
			f[l++] = *s;
		s++;
	}
	f[l] = 0;
}

static void backspace(void)
{
	char *f = focus ? f_pass : f_ssid;
	size_t l = strlen(f);

	while (l && (f[l - 1] & 0xc0) == 0x80)
		l--;
	f[l ? l - 1 : 0] = 0;
}

static int key(XKeyEvent *e)
{
	char s[16];
	KeySym k;
	int n = XLookupString(e, s, sizeof(s), &k, NULL);

	if (k == XK_Return || k == XK_KP_Enter) {
		if (form && focus == 0) {
			focus = 1;
			return 1;
		}
		return press(0);
	}
	if (form) {
		if (k == XK_Escape)
			form_close();
		else if (k == XK_BackSpace || k == XK_Delete)
			backspace();
		else if (k == XK_Tab || k == XK_Up || k == XK_Down)
			focus = form_other ? !focus : 1;
		else if (!(e->state & (ControlMask | Mod1Mask)))
			type_text(s, n);
		return 1;
	}
	switch (k) {
	case XK_Up: case XK_k:
		if (sel > 0)
			sel--;
		break;
	case XK_Down: case XK_j:
		if (sel < nap - 1)
			sel++;
		break;
	case XK_s: case XK_r:
		return press(1);
	case XK_o:
		form_open(NULL);
		break;
	case XK_Escape: case XK_q:
		return 0;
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
	buf = XCreatePixmap(dpy, win, W, H, DefaultDepth(dpy, DefaultScreen(dpy)));
	if (xd)
		XftDrawChange(xd, buf);
	else
		xd = XftDrawCreate(dpy, buf, DefaultVisual(dpy, DefaultScreen(dpy)),
				   DefaultColormap(dpy, DefaultScreen(dpy)));
}

int main(void)
{
	Atom del, type, dialog;
	XClassHint cls = { (char *)"xwifi", (char *)"Xwifi" };
	int scr, i, run = 1, dirty;
	XEvent e;

	dpy = XOpenDisplay(NULL);
	if (!dpy) {
		fprintf(stderr, "xwifi: cannot open the display\n");
		return 1;
	}
	scr = DefaultScreen(dpy);
	font = XftFontOpenName(dpy, scr, "DejaVu Sans Mono:pixelsize=16");
	if (!font) {
		fprintf(stderr, "xwifi: no font\n");
		return 1;
	}
	for (i = 0; i < NCOL; i++)
		XftColorAllocName(dpy, DefaultVisual(dpy, scr), DefaultColormap(dpy, scr),
				  col_name[i], &col[i]);
	win = XCreateSimpleWindow(dpy, RootWindow(dpy, scr), 10, 26, W, H, 1,
				  col[C_SEL].pixel, col[C_BG].pixel);
	XSetWindowBackgroundPixmap(dpy, win, None); /* no flicker */
	XStoreName(dpy, win, "Wi-Fi");
	XSetClassHint(dpy, win, &cls);
	/* A dialog floats in dwm. */
	type = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
	dialog = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DIALOG", False);
	XChangeProperty(dpy, win, type, XA_ATOM, 32, PropModeReplace, (unsigned char *)&dialog, 1);
	del = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
	XSetWMProtocols(dpy, win, &del, 1);
	XSelectInput(dpy, win, ExposureMask | KeyPressMask | ButtonPressMask | StructureNotifyMask);
	gc = XCreateGC(dpy, win, 0, NULL);
	XSetGraphicsExposures(dpy, gc, False);
	resize(W, H);
	XMapRaised(dpy, win);
	wifid_open();

	while (run) {
		struct pollfd p[2] = {
			{ .fd = ConnectionNumber(dpy), .events = POLLIN },
			{ .fd = fd, .events = POLLIN },
		};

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
					run = click(e.xbutton.x, e.xbutton.y);
				else if (e.xbutton.button == Button4 && sel > 0)
					sel--;
				else if (e.xbutton.button == Button5 && sel < nap - 1)
					sel++;
				break;
			case KeyPress:
				run = key(&e.xkey);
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
		p[1].fd = fd;
		i = poll(p, 2, fd < 0 ? 2000 : !strcmp(st_name, "connected") ? 5000 : -1);
		if (!i) {
			if (fd < 0)
				wifid_open();
			else
				cmd("status", NULL, NULL); /* signal strength */
			draw();
		} else if (i > 0 && p[1].revents && fd >= 0) {
			wifid_read();
			draw();
		}
	}
	XCloseDisplay(dpy);
	return 0;
}
