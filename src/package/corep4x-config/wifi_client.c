// SPDX-License-Identifier: GPL-2.0-only
/*
 * Shared wifid abstract-socket client for config-x11 and config-tui.
 */
#include "wifi_client.h"

#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define LEN(a) ((int)(sizeof(a) / sizeof((a)[0])))

static void setstr(char *d, size_t max, const char *s)
{
	snprintf(d, max, "%s", s ? s : "");
}

static void esc(char *o, size_t omax, const char *s)
{
	size_t n = 0;

	for (; *s && n + 4 < omax; s++) {
		unsigned char c = (unsigned char)*s;

		if (c <= ' ' || c == '%' || c == 127)
			n += (size_t)snprintf(o + n, omax - n, "%%%02X", c);
		else
			o[n++] = (char)c;
	}
	o[n] = '\0';
}

static void unesc(char *s)
{
	char *o = s;
	unsigned int v;

	for (; *s; s++) {
		if (*s == '%' && s[1] && s[2] && sscanf(s + 1, "%2x", &v) == 1 && v) {
			*o++ = (char)v;
			s += 2;
		} else {
			*o++ = *s;
		}
	}
	*o = '\0';
}

void wifi_init(struct wifi_state *w)
{
	memset(w, 0, sizeof(*w));
	w->fd = -1;
	w->sel = -1;
}

void wifi_close(struct wifi_state *w)
{
	if (w->fd >= 0) {
		close(w->fd);
		w->fd = -1;
	}
}

void wifi_cmd(struct wifi_state *w, const char *c, const char *a, const char *b)
{
	char l[400], ea[110] = "", eb[210] = "";
	int n;

	if (a)
		esc(ea, sizeof(ea), a);
	if (b)
		esc(eb, sizeof(eb), b);
	n = snprintf(l, sizeof(l), "%s%s%s%s%s\n", c, a ? "\t" : "", ea, b ? "\t" : "", eb);
	if (w->fd >= 0 && send(w->fd, l, (size_t)n, MSG_NOSIGNAL) != n) {
		close(w->fd);
		w->fd = -1;
	}
}

void wifi_open(struct wifi_state *w)
{
	struct sockaddr_un a;
	const char *name = getenv("COREP4X_WIFI_SOCK");
	size_t nlen;

	if (!name || !name[0])
		name = "corep4x-wifi";
	nlen = strlen(name);
	if (nlen >= sizeof(a.sun_path) - 1)
		nlen = sizeof(a.sun_path) - 2;

	memset(&a, 0, sizeof(a));
	a.sun_family = AF_UNIX;
	memcpy(a.sun_path + 1, name, nlen);

	if (w->fd >= 0)
		close(w->fd);
	w->fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (w->fd < 0) {
		setstr(w->message, sizeof(w->message), "socket error");
		return;
	}
	if (connect(w->fd, (struct sockaddr *)&a,
		    (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + nlen)) < 0) {
		close(w->fd);
		w->fd = -1;
		setstr(w->message, sizeof(w->message), "wifid is not running");
		return;
	}
	w->nrx = 0;
	w->message[0] = '\0';
	wifi_cmd(w, "status", NULL, NULL);
	wifi_cmd(w, "results", NULL, NULL);
	wifi_cmd(w, "scan", NULL, NULL);
}

static void wifi_line(struct wifi_state *w, char *l)
{
	char *f[6], *e, keep[33] = "";
	int i;

	for (i = 0; i < 6; i++) {
		f[i] = l ? l : (char *)"";
		e = l ? strchr(l, '\t') : NULL;
		if (e)
			*e++ = '\0';
		l = e;
	}
	for (i = 1; i < 6; i++)
		if (f[i][0])
			unesc(f[i]);

	if (!strcmp(f[0], "state")) {
		setstr(w->st_name, sizeof(w->st_name), f[1]);
		setstr(w->st_ssid, sizeof(w->st_ssid), f[2]);
		setstr(w->st_ip, sizeof(w->st_ip), f[3]);
		w->st_rssi = atoi(f[4]);
		setstr(w->st_text, sizeof(w->st_text), f[5]);
		w->message[0] = '\0';
		if (strstr(w->st_text, "password"))
			setstr(w->bad_ssid, sizeof(w->bad_ssid), w->st_ssid);
		else if (!strcmp(w->st_name, "connected"))
			w->bad_ssid[0] = '\0';
	} else if (!strcmp(f[0], "scanning")) {
		w->scanning = 1;
	} else if (!strcmp(f[0], "scan-begin")) {
		w->nnew = 0;
	} else if (!strcmp(f[0], "ap") && w->nnew < WIFI_MAX_AP) {
		struct wifi_ap *ap = &w->newap[w->nnew++];

		setstr(ap->ssid, sizeof(ap->ssid), f[1]);
		ap->rssi = atoi(f[2]);
		ap->auth = atoi(f[3]);
		ap->channel = atoi(f[4]);
		ap->saved = atoi(f[5]);
	} else if (!strcmp(f[0], "scan-end")) {
		if (w->sel >= 0 && w->sel < w->nap)
			setstr(keep, sizeof(keep), w->aps[w->sel].ssid);
		memcpy(w->aps, w->newap, sizeof(w->aps));
		w->nap = w->nnew;
		w->sel = -1;
		for (i = 0; i < w->nap; i++)
			if (keep[0] && !strcmp(w->aps[i].ssid, keep))
				w->sel = i;
		if (w->sel < 0 && w->nap > 0)
			w->sel = 0;
		w->scanning = 0;
	} else if (!strcmp(f[0], "error")) {
		setstr(w->message, sizeof(w->message), f[1]);
		w->scanning = 0;
	}
}

int wifi_read(struct wifi_state *w)
{
	ssize_t n;
	char *e;

	if (w->fd < 0)
		return 0;
	n = recv(w->fd, w->rx + w->nrx, sizeof(w->rx) - 1 - w->nrx, MSG_DONTWAIT);
	if (n < 0 && (errno == EAGAIN || errno == EINTR))
		return 0;
	if (n <= 0 || w->nrx + (size_t)n >= sizeof(w->rx) - 1) {
		close(w->fd);
		w->fd = -1;
		w->scanning = 0;
		setstr(w->message, sizeof(w->message), "wifid has stopped");
		return 1;
	}
	w->nrx += (size_t)n;
	w->rx[w->nrx] = '\0';
	while ((e = strchr(w->rx, '\n')) != NULL) {
		*e++ = '\0';
		wifi_line(w, w->rx);
		w->nrx -= (size_t)(e - w->rx);
		memmove(w->rx, e, w->nrx + 1);
	}
	return 1;
}

int wifi_is_open_auth(int auth)
{
	return auth == 0 || auth == 9;
}

const char *wifi_auth_name(int auth)
{
	static const char *const n[] = {
		"open", "WEP", "WPA", "WPA2", "WPA2", "802.1X", "WPA3", "WPA3",
	};

	return auth >= 0 && auth < LEN(n) ? n[auth] : auth == 9 ? "open" : "other";
}

int wifi_is_busy(const struct wifi_state *w)
{
	return !strcmp(w->st_name, "connecting") || !strcmp(w->st_name, "dhcp");
}

int wifi_is_current(const struct wifi_state *w, const char *ssid)
{
	return (wifi_is_busy(w) || !strcmp(w->st_name, "connected")) &&
	       !strcmp(w->st_ssid, ssid);
}
