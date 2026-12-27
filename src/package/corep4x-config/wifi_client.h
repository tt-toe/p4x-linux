// SPDX-License-Identifier: GPL-2.0-only
#ifndef COREP4X_WIFI_CLIENT_H
#define COREP4X_WIFI_CLIENT_H

#include <stddef.h>

#define WIFI_MAX_AP 24

struct wifi_ap {
	char ssid[33];
	int rssi;
	int auth;
	int channel;
	int saved;
};

struct wifi_state {
	int fd;
	char rx[2048];
	size_t nrx;

	struct wifi_ap aps[WIFI_MAX_AP];
	struct wifi_ap newap[WIFI_MAX_AP];
	int nap;
	int nnew;
	int sel;
	int scanning;

	char st_name[20];
	char st_ssid[33];
	char st_ip[32];
	char st_text[64];
	char message[80];
	int st_rssi;
	char bad_ssid[33];
};

void wifi_init(struct wifi_state *w);
void wifi_open(struct wifi_state *w);
void wifi_close(struct wifi_state *w);
void wifi_cmd(struct wifi_state *w, const char *c, const char *a, const char *b);
int wifi_read(struct wifi_state *w); /* returns 1 if state changed */

int wifi_is_open_auth(int auth);
const char *wifi_auth_name(int auth);
int wifi_is_busy(const struct wifi_state *w);
int wifi_is_current(const struct wifi_state *w, const char *ssid);

#endif
