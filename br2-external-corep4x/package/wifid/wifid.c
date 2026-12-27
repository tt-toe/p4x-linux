// SPDX-License-Identifier: GPL-2.0-only
/*
 * wifid / wifictl - Wi-Fi control for a Stamp-AddOn C6 (ESP-Hosted 2.x or 3.x).
 *
 * The C6 does everything up to WPA; Linux only sends RPC messages through
 * /dev/esps0 and gets Ethernet frames on wlan0. The messages are protobuf
 * (rpc_v2.proto of esp-hosted-mcu, the same in 2.12), coded by hand here: the vendor library
 * needs the whole ESP-IDF build system.
 *
 * Clients use an abstract Unix socket, which also works from the X11 chroot.
 * One line per message, TAB between the fields, other bytes as %XX:
 *   > scan | status | connect SSID [PASSWORD] | disconnect | forget SSID
 *   < state NAME SSID IP RSSI TEXT
 *   < scan-begin, ap SSID RSSI AUTH CHANNEL SAVED, scan-end
 *   < error TEXT
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <net/if_arp.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define MAX_AP 24
#define MAX_NET 16
#define MAX_CLIENT 4
#define LINE 512

/* RpcId of rpc_v2.proto; a response is the request + 256. */
enum {
	GET_MAC = 257, SET_MODE = 260, WIFI_INIT = 278, WIFI_START = 280,
	WIFI_CONNECT = 282, WIFI_DISCONNECT = 283, SET_CONFIG = 284,
	SCAN_START = 286, SCAN_RECORDS = 289, STA_AP_INFO = 294,
	SET_STORAGE = 313, FEATURE_CONTROL = 387,
	EV_INIT = 769, EV_SCAN_DONE = 774, EV_CONNECTED = 775,
	EV_DISCONNECTED = 776,
};

static const char *opt_dev = "/dev/esps0", *opt_conf = "/etc/wifi.conf";
static const char *opt_sock = "corep4x-wifi", *opt_if = "wlan0";
static int opt_dry; /* tests: no interface, DHCP or Bluetooth */

static void logmsg(const char *f, ...)
{
	va_list a;

	va_start(a, f);
	fputs("wifid: ", stderr);
	vfprintf(stderr, f, a);
	fputc('\n', stderr);
	va_end(a);
}

static int64_t now_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

/* ---- protobuf ---- */

struct pb {
	uint8_t b[768];
	size_t n;
};

static void pb_byte(struct pb *p, uint8_t v)
{
	if (p->n < sizeof(p->b))
		p->b[p->n++] = v;
}

static void pb_varint(struct pb *p, uint64_t v)
{
	for (; v > 127; v >>= 7)
		pb_byte(p, v | 128);
	pb_byte(p, v);
}

static void pb_int(struct pb *p, unsigned int field, int64_t v)
{
	if (!v)
		return; /* proto3 default */
	pb_varint(p, field << 3);
	pb_varint(p, v);
}

static void pb_bytes(struct pb *p, unsigned int field, const void *d, size_t n)
{
	const uint8_t *s = d;

	pb_varint(p, field << 3 | 2);
	pb_varint(p, n);
	while (n--)
		pb_byte(p, *s++);
}

static void pb_msg(struct pb *p, unsigned int field, const struct pb *m)
{
	pb_bytes(p, field, m->b, m->n);
}

struct view {
	const uint8_t *p, *e;
};

struct field {
	unsigned int id;
	int64_t v;      /* varint */
	struct view s;  /* bytes or message */
};

static int get_varint(struct view *r, uint64_t *v)
{
	int shift = 0;

	*v = 0;
	while (r->p < r->e && shift < 64) {
		uint8_t b = *r->p++;

		*v |= (uint64_t)(b & 127) << shift;
		if (!(b & 128))
			return 1;
		shift += 7;
	}
	return 0;
}

static int next_field(struct view *r, struct field *f)
{
	uint64_t t, n;

	f->v = 0;
	f->s.p = f->s.e = NULL;
	if (r->p >= r->e || !get_varint(r, &t))
		return 0;
	f->id = t >> 3;
	switch (t & 7) {
	case 0:
		if (!get_varint(r, &n))
			return 0;
		f->v = n;
		return 1;
	case 1:
	case 5:
		n = (t & 7) == 1 ? 8 : 4;
		break;
	case 2:
		if (!get_varint(r, &n))
			return 0;
		break;
	default:
		return 0;
	}
	if (n > (size_t)(r->e - r->p))
		return 0;
	f->s.p = r->p;
	f->s.e = r->p += n;
	return 1;
}

static struct view sub(struct view m, unsigned int id)
{
	struct field f;
	struct view none = { NULL, NULL };

	while (next_field(&m, &f))
		if (f.id == id)
			return f.s;
	return none;
}

static int64_t num(struct view m, unsigned int id)
{
	struct field f;

	while (next_field(&m, &f))
		if (f.id == id)
			return f.v;
	return 0;
}

/* ---- state ---- */

struct ap {
	char ssid[33];
	int rssi, auth, channel;
};

struct net {
	char ssid[33], psk[65];
};

struct client {
	int fd;
	size_t n;
	char buf[LINE];
};

enum state { ST_NODEV, ST_IDLE, ST_CONNECTING, ST_DHCP, ST_CONNECTED, ST_FAILED };
static const char *const state_name[] = {
	"no-module", "idle", "connecting", "dhcp", "connected", "failed",
};

static struct ap aps[MAX_AP];
static int nap;
static struct net nets[MAX_NET];
static int nnet;
static struct client clients[MAX_CLIENT];
static enum state state = ST_NODEV;
static struct net want;         /* the network to be connected to */
static int want_auto;           /* reconnect to it (it has worked before) */
static int tries, scanning, auto_scan;
static char text[64];
static int64_t t_retry, t_scan_limit, t_connect_limit, t_ip;
static int dev = -1;
static uint32_t uid;
static pid_t dhcp_pid;
static volatile sig_atomic_t quit;

static void esc(char *out, size_t max, const char *s)
{
	size_t n = 0;

	for (; *s && n + 4 < max; s++) {
		unsigned char c = *s;

		if (c <= ' ' || c == '%' || c == 127)
			n += sprintf(out + n, "%%%02X", c);
		else
			out[n++] = c;
	}
	out[n] = 0;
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

static void copy_view(char *d, size_t max, struct view v)
{
	size_t n = v.e - v.p;

	if (n >= max)
		n = max - 1;
	if (n)
		memcpy(d, v.p, n);
	d[n] = 0;
}

/* ---- saved networks ---- */

static void conf_load(void)
{
	char l[LINE], *ssid, *psk;
	FILE *f = fopen(opt_conf, "re");

	nnet = 0;
	while (f && nnet < MAX_NET && fgets(l, sizeof(l), f)) {
		l[strcspn(l, "\r\n")] = 0;
		if (!l[0] || l[0] == '#')
			continue;
		ssid = l;
		psk = strchr(l, '\t');
		if (psk)
			*psk++ = 0;
		unesc(ssid);
		snprintf(nets[nnet].ssid, sizeof(nets[0].ssid), "%s", ssid);
		if (psk)
			unesc(psk);
		snprintf(nets[nnet].psk, sizeof(nets[0].psk), "%s", psk ? psk : "");
		nnet++;
	}
	if (f)
		fclose(f);
}

static void conf_save(void)
{
	char tmp[128], a[128], b[256];
	int fd, i, ok;
	FILE *f;

	snprintf(tmp, sizeof(tmp), "%s.new", opt_conf);
	unlink(tmp);
	fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	f = fd < 0 ? NULL : fdopen(fd, "w");
	if (!f) {
		logmsg("cannot write %s: %s", tmp, strerror(errno));
		if (fd >= 0)
			close(fd);
		return;
	}
	fputs("# SSID<TAB>password, written by wifid. Special bytes are %XX.\n", f);
	for (i = 0; i < nnet; i++) {
		esc(a, sizeof(a), nets[i].ssid);
		esc(b, sizeof(b), nets[i].psk);
		fprintf(f, "%s\t%s\n", a, b);
	}
	ok = !fflush(f) && !fsync(fd);
	ok = !fclose(f) && ok;
	if (!ok || rename(tmp, opt_conf)) {
		logmsg("cannot write %s: %s", opt_conf, strerror(errno));
		unlink(tmp);
	}
}

static struct net *net_find(const char *ssid)
{
	int i;

	for (i = 0; i < nnet; i++)
		if (!strcmp(nets[i].ssid, ssid))
			return &nets[i];
	return NULL;
}

static void net_forget(const char *ssid)
{
	struct net *n = net_find(ssid);

	if (!n)
		return;
	memmove(n, n + 1, (char *)&nets[nnet] - (char *)(n + 1));
	nnet--;
}

/* The last network that worked comes first. */
static void net_remember(const struct net *w)
{
	struct net *n = net_find(w->ssid), copy = *w;

	if (n == nets && !strcmp(n->psk, w->psk))
		return;
	net_forget(copy.ssid);
	if (nnet == MAX_NET)
		nnet--;
	memmove(nets + 1, nets, nnet * sizeof(nets[0]));
	nets[0] = copy;
	nnet++;
	conf_save();
}

/* ---- clients ---- */

static void client_drop(struct client *c)
{
	close(c->fd);
	c->fd = -1;
}

static void client_send(struct client *c, const char *l)
{
	size_t n = strlen(l);

	if (c->fd >= 0 && send(c->fd, l, n, MSG_DONTWAIT | MSG_NOSIGNAL) != (ssize_t)n)
		client_drop(c); /* it does not read */
}

static void broadcast(const char *l)
{
	int i;

	for (i = 0; i < MAX_CLIENT; i++)
		client_send(&clients[i], l);
}

static int if_ioctl(unsigned long req, struct ifreq *r)
{
	int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0), ret;

	snprintf(r->ifr_name, sizeof(r->ifr_name), "%s", opt_if);
	ret = s < 0 ? -1 : ioctl(s, req, r);
	if (s >= 0)
		close(s);
	return ret;
}

static void get_ip(char *ip, size_t max)
{
	struct ifreq r = { 0 };

	ip[0] = 0;
	if (opt_dry) {
		snprintf(ip, max, "192.0.2.1");
		return;
	}
	if (!if_ioctl(SIOCGIFADDR, &r))
		inet_ntop(AF_INET, &((struct sockaddr_in *)&r.ifr_addr)->sin_addr, ip, max);
	if (!strcmp(ip, "0.0.0.0"))
		ip[0] = 0;
}

static int rssi_now;

static void state_line(char *l, size_t max)
{
	char s[128], t[200], ip[32] = "";

	esc(s, sizeof(s), state == ST_IDLE || state == ST_NODEV ? "" : want.ssid);
	esc(t, sizeof(t), text);
	if (state == ST_CONNECTED)
		get_ip(ip, sizeof(ip));
	snprintf(l, max, "state\t%s\t%s\t%s\t%d\t%s\n", state_name[state], s, ip,
		 state == ST_CONNECTED ? rssi_now : 0, t);
}

static void set_state(enum state s, const char *t)
{
	char l[LINE];

	state = s;
	snprintf(text, sizeof(text), "%s", t);
	state_line(l, sizeof(l));
	broadcast(l);
	logmsg("%s%s%s", state_name[s], t[0] ? ": " : "", t);
}

static void send_scan(struct client *c)
{
	char l[LINE], s[128];
	int i;

	client_send(c, "scan-begin\n");
	for (i = 0; i < nap; i++) {
		esc(s, sizeof(s), aps[i].ssid);
		snprintf(l, sizeof(l), "ap\t%s\t%d\t%d\t%d\t%d\n", s, aps[i].rssi,
			 aps[i].auth, aps[i].channel, !!net_find(aps[i].ssid));
		client_send(c, l);
	}
	client_send(c, "scan-end\n");
}

/* ---- RPC ---- */

static uint8_t rx[8192];
static size_t nrx;

static int rpc_send(unsigned int id, const struct pb *body)
{
	uint8_t out[1100];
	struct pb m = { .n = 0 };

	pb_int(&m, 1, 1); /* Req */
	pb_int(&m, 2, id);
	pb_int(&m, 3, ++uid);
	pb_msg(&m, id, body);
	/* TLV: endpoint name, then data. The driver wants one write per frame. */
	memcpy(out, "\1\6\0RPCRsp\2", 10);
	out[10] = m.n;
	out[11] = m.n >> 8;
	memcpy(out + 12, m.b, m.n);
	if (write(dev, out, 12 + m.n) != (ssize_t)(12 + m.n)) {
		logmsg("write to %s: %s", opt_dev, strerror(errno));
		return -1;
	}
	return 0;
}

/* Take one frame out of rx[]. The view is valid until the next read. */
static int rx_frame(struct view *msg, uint8_t *copy, size_t max)
{
	size_t len;

	for (;;) {
		uint8_t *s;

		if (nrx < 12)
			return 0;
		len = rx[10] | rx[11] << 8;
		if (!memcmp(rx, "\1\6\0RPC", 6) && rx[9] == 2 && len <= max) {
			if (nrx < 12 + len)
				return 0;
			memcpy(copy, rx + 12, len);
			nrx -= 12 + len;
			memmove(rx, rx + 12 + len, nrx);
			msg->p = copy;
			msg->e = copy + len;
			return 1;
		}
		/* Lost sync (a full kernel buffer drops data): next header. */
		s = memmem(rx + 1, nrx - 1, "\1\6\0RPC", 6);
		if (!s) {
			nrx = 0;
			return 0;
		}
		nrx -= s - rx;
		memmove(rx, s, nrx);
	}
}

static int rx_fill(int timeout)
{
	struct pollfd p = { .fd = dev, .events = POLLIN };
	ssize_t n;

	if (poll(&p, 1, timeout) <= 0)
		return 0;
	if (p.revents & (POLLERR | POLLHUP | POLLNVAL))
		return -1;
	n = read(dev, rx + nrx, sizeof(rx) - nrx);
	if (n < 0)
		return errno == EAGAIN || errno == EINTR ? 0 : -1;
	nrx += n;
	return n > 0;
}

static struct pb deferred[8]; /* events that came while waiting for a response */
static int ndeferred;

/* Returns the "resp" code (0 = ESP_OK) or -1; *out is the response body. */
static int rpc(unsigned int id, const struct pb *body, struct view *out)
{
	static uint8_t msg[sizeof(rx)];
	int64_t end = now_ms() + 6000;
	struct view m, r;
	int e;

	if (dev < 0 || rpc_send(id, body))
		return -1;
	while (now_ms() < end) {
		while (rx_frame(&m, msg, sizeof(msg))) {
			unsigned int got = num(m, 2);

			if (got == id + 256 && (uint32_t)num(m, 3) == uid) {
				r = sub(m, got);
				if (out)
					*out = r;
				/* "resp" is field 1 except for GetMacAddress */
				e = num(r, id == GET_MAC ? 2 : 1);
				if (e)
					logmsg("request %u: error 0x%x", id, e);
				return e;
			}
			if (got > 768 && ndeferred < 8 &&
			    (size_t)(m.e - m.p) <= sizeof(deferred[0].b)) {
				struct pb *d = &deferred[ndeferred++];

				d->n = m.e - m.p;
				memcpy(d->b, m.p, d->n);
			}
		}
		e = rx_fill(end - now_ms());
		if (e < 0)
			break;
	}
	logmsg("request %u: no response", id);
	return -1;
}

static int rpc_simple(unsigned int id)
{
	struct pb b = { .n = 0 };

	return rpc(id, &b, NULL);
}

static int rpc_1(unsigned int id, int v)
{
	struct pb b = { .n = 0 };

	pb_int(&b, 1, v);
	return rpc(id, &b, NULL);
}

/* ---- network interface ---- */

static void link_down(void)
{
	struct ifreq r = { 0 };

	if (dhcp_pid > 0)
		kill(dhcp_pid, SIGTERM); /* its script clears the address */
	dhcp_pid = 0;
	if (!opt_dry) {
		r.ifr_addr.sa_family = AF_INET;
		if_ioctl(SIOCSIFADDR, &r);
	}
}

static pid_t spawn(char *const argv[])
{
	pid_t p = fork();

	if (!p) {
		int fd = open("/dev/null", O_RDWR);

		signal(SIGTERM, SIG_DFL);
		signal(SIGINT, SIG_DFL);
		signal(SIGCHLD, SIG_DFL);
		dup2(fd, 0);
		dup2(fd, 1);
		dup2(fd, 2);
		setenv("TMPDIR", "/run", 1); /* /tmp is on the read-only root */
		execvp(argv[0], argv);
		_exit(127);
	}
	return p;
}

static void link_up(void)
{
	char *argv[] = { "udhcpc", "-f", "-S", "-i", (char *)opt_if, "-t", "5",
			 "-T", "2", "-A", "5", NULL };
	struct ifreq r = { 0 };

	if (opt_dry)
		return;
	if (dhcp_pid > 0)
		kill(dhcp_pid, SIGTERM);
	if (!if_ioctl(SIOCGIFFLAGS, &r)) {
		r.ifr_flags |= IFF_UP | IFF_RUNNING;
		if_ioctl(SIOCSIFFLAGS, &r);
	}
	dhcp_pid = spawn(argv);
}

/* ---- actions ---- */

static void start_scan(void)
{
	struct pb b = { .n = 0 };

	if (state == ST_NODEV || scanning || state == ST_CONNECTING)
		return;
	/* No config: active scan of all channels; field 2 "block" stays false. */
	if (rpc(SCAN_START, &b, NULL)) {
		broadcast("error\tscan%20failed\n");
		return;
	}
	scanning = 1;
	t_scan_limit = now_ms() + 15000;
	broadcast("scanning\n");
}

static void try_connect(void)
{
	struct pb cfg = { .n = 0 }, sta = { .n = 0 }, body = { .n = 0 };
	struct pb pmf = { .n = 0 }, thr = { .n = 0 };

	t_retry = 0;
	pb_bytes(&sta, 1, want.ssid, strlen(want.ssid));
	pb_bytes(&sta, 2, want.psk, strlen(want.psk));
	pb_int(&sta, 3, 1);  /* scan all channels, take the strongest */
	pb_int(&thr, 1, -127);
	pb_msg(&sta, 9, &thr);
	pb_int(&pmf, 1, 1);  /* PMF capable, needed for WPA3 */
	pb_msg(&sta, 10, &pmf);
	pb_int(&sta, 12, 3); /* SAE: hunt-and-peck and hash-to-element */
	pb_msg(&cfg, 2, &sta);
	pb_msg(&body, 2, &cfg); /* field 1, interface 0 = station */

	tries++;
	set_state(ST_CONNECTING, "");
	t_connect_limit = now_ms() + 25000;
	if (rpc(SET_CONFIG, &body, NULL) || rpc_simple(WIFI_CONNECT))
		set_state(ST_FAILED, "request refused");
}

static int leaving; /* disconnect events that we have caused */

static void drop_link(void)
{
	if (state == ST_CONNECTED || state == ST_DHCP || state == ST_CONNECTING) {
		leaving = 1;
		rpc_simple(WIFI_DISCONNECT);
		link_down();
	}
	t_retry = 0;
}

static void connect_to(const char *ssid, const char *psk, int automatic)
{
	struct net n;

	/* ssid may point into want or nets[] */
	snprintf(n.ssid, sizeof(n.ssid), "%s", ssid);
	snprintf(n.psk, sizeof(n.psk), "%s", psk);
	drop_link();
	want = n;
	want_auto = automatic;
	tries = 0;
	try_connect();
}

static void auto_connect(void)
{
	const struct ap *best = NULL;
	int i;

	for (i = 0; i < nap; i++)
		if (net_find(aps[i].ssid) && (!best || aps[i].rssi > best->rssi))
			best = &aps[i];
	if (best)
		connect_to(best->ssid, net_find(best->ssid)->psk, 1);
	else if (nnet)
		t_retry = now_ms() + 30000;
}

static int ap_cmp(const void *a, const void *b)
{
	return ((const struct ap *)b)->rssi - ((const struct ap *)a)->rssi;
}

static void scan_done(void)
{
	struct pb b = { .n = 0 };
	struct view r = { NULL, NULL };
	struct field f;
	int i;

	if (!scanning)
		return;
	scanning = 0;
	pb_int(&b, 1, MAX_AP);
	nap = 0;
	if (!rpc(SCAN_RECORDS, &b, &r)) {
		while (next_field(&r, &f) && nap < MAX_AP) {
			struct ap *a = &aps[nap];

			if (f.id != 3)
				continue;
			copy_view(a->ssid, sizeof(a->ssid), sub(f.s, 2));
			a->ssid[strcspn(a->ssid, "\n")] = 0;
			a->channel = num(f.s, 3);
			a->rssi = num(f.s, 5);
			a->auth = num(f.s, 6);
			if (!a->ssid[0])
				continue; /* hidden */
			for (i = 0; i < nap; i++)
				if (!strcmp(aps[i].ssid, a->ssid))
					break;
			if (i < nap) { /* same network, keep the strongest */
				if (a->rssi > aps[i].rssi)
					aps[i] = *a;
				continue;
			}
			nap++;
		}
	}
	qsort(aps, nap, sizeof(aps[0]), ap_cmp);
	for (i = 0; i < MAX_CLIENT; i++)
		send_scan(&clients[i]);
	if (auto_scan && state == ST_IDLE)
		auto_connect();
	auto_scan = 0;
}

static const char *reason_text(int r)
{
	switch (r) {
	case 2: case 15: case 202: case 204:
		return "wrong password?";
	case 201: case 210: case 211: case 212:
		return "network not found";
	case 200:
		return "signal lost";
	case 5: case 203:
		return "access point refused";
	}
	return NULL;
}

static void disconnected(int reason)
{
	static const int delay[] = { 1, 2, 5, 10, 30, 60 };
	const char *t = reason_text(reason);
	char buf[40];

	if (leaving) {
		leaving = 0;
		return;
	}
	if (state != ST_CONNECTING && state != ST_DHCP && state != ST_CONNECTED)
		return;
	logmsg("disconnected, reason %d", reason);
	if (state != ST_CONNECTING) {
		link_down();
		tries = 0;
	}
	if (!t) {
		snprintf(buf, sizeof(buf), "disconnected (%d)", reason);
		t = buf;
	}
	/* A first handshake can fail by chance, so try a new network twice. */
	if (want_auto || tries < 2)
		t_retry = now_ms() + 1000 * delay[tries < 6 ? tries : 5];
	if (t_retry)
		set_state(ST_CONNECTING, t);
	else
		set_state(ST_FAILED, t);
}

static int c6_start(void);

static void event(struct view m)
{
	unsigned int id = num(m, 2);
	struct view b = sub(m, id);

	switch (id) {
	case EV_INIT:
		/* The C6 was restarted under us: everything must be set again. */
		if (state != ST_NODEV) {
			logmsg("the C6 was restarted");
			link_down();
			scanning = 0;
			c6_start();
		}
		break;
	case EV_SCAN_DONE:
		scan_done();
		break;
	case EV_CONNECTED:
		leaving = 0;
		if (state != ST_CONNECTING)
			break;
		tries = 0;
		t_retry = 0;
		want_auto = 1;
		net_remember(&want);
		set_state(ST_DHCP, "");
		link_up();
		t_ip = now_ms() + 300;
		break;
	case EV_DISCONNECTED:
		disconnected(num(sub(b, 2), 4));
		break;
	}
}

static void bluetooth_on(void)
{
	struct pb b = { .n = 0 };
	int s, i;

	if (!opt_dry) {
		s = socket(31 /* AF_BLUETOOTH */, SOCK_RAW | SOCK_CLOEXEC, 1 /* HCI */);
		if (s >= 0) {
			/* Kernel esp-hosted already initialized C6 BT before hci_register_dev;
			 * try bringing hci0 up directly first. */
			if (ioctl(s, _IOW('H', 201, int), 0) == 0 || errno == EALREADY) {
				logmsg("Bluetooth hci0 is up");
				close(s);
				return;
			}
			close(s);
		}
	}

	/* Feature 1 = Bluetooth; command 1 = init, 3 = enable the controller. */
	pb_int(&b, 1, 1);
	pb_int(&b, 2, 1);
	if (rpc(FEATURE_CONTROL, &b, NULL))
		return;
	b.n = 0;
	pb_int(&b, 1, 1);
	pb_int(&b, 2, 3);
	if (rpc(FEATURE_CONTROL, &b, NULL) || opt_dry)
		return;
	s = socket(31 /* AF_BLUETOOTH */, SOCK_RAW | SOCK_CLOEXEC, 1 /* HCI */);
	if (s < 0)
		return;
	/* Wait for C6 BT controller to finish starting before HCIDEVUP. */
	usleep(500000);
	for (i = 0; i < 3; i++)
		if (!ioctl(s, _IOW('H', 201, int), 0) || errno == EALREADY) {
			logmsg("Bluetooth hci0 is up");
			break;
		}
	if (i == 3)
		logmsg("Bluetooth hci0: %s", strerror(errno));
	close(s);
}

static int c6_start(void)
{
	/*
	 * wifi_init_config with the defaults of ESP-IDF 5.5 for the C6 firmware
	 * of docs/06. The C6 replaces cache_tx_buf_num and feature_caps.
	 */
	static const struct { uint8_t field; int v; } init[] = {
		{ 1, 20 }, { 2, 64 }, { 3, 1 }, { 5, 64 }, { 8, 1 }, { 9, 1 },
		{ 11, 1 }, { 13, 32 }, { 15, 752 }, { 16, 32 }, { 18, 1 },
		{ 19, 7 }, { 20, 0x1F2F3F4F }, { 22, 5 }, { 23, 3 },
	};
	struct pb cfg = { .n = 0 }, body = { .n = 0 };
	struct view r = { NULL, NULL }, mac;
	struct ifreq ifr = { 0 };
	unsigned int i;

	for (i = 0; i < sizeof(init) / sizeof(init[0]); i++)
		pb_int(&cfg, init[i].field, init[i].v);
	pb_msg(&body, 1, &cfg);
	if (rpc(WIFI_INIT, &body, NULL) || rpc_1(SET_STORAGE, 1 /* RAM */) ||
	    rpc_1(SET_MODE, 1 /* station */))
		return -1;
	body.n = 0;
	if (rpc(GET_MAC, &body, &r))
		return -1;
	mac = sub(r, 1);
	if (mac.e - mac.p == 6 && !opt_dry) {
		ifr.ifr_hwaddr.sa_family = ARPHRD_ETHER;
		memcpy(ifr.ifr_hwaddr.sa_data, mac.p, 6);
		if (if_ioctl(SIOCSIFHWADDR, &ifr))
			logmsg("%s: %s", opt_if, strerror(errno));
	}
	if (rpc_simple(WIFI_START))
		return -1;
	bluetooth_on();
	set_state(ST_IDLE, "");
	if (nnet) {
		auto_scan = 1;
		start_scan();
	}
	return 0;
}

static void command(struct client *c, char *l)
{
	char *a = strchr(l, '\t'), *b = NULL, line[LINE];
	struct net *n;

	if (a) {
		*a++ = 0;
		b = strchr(a, '\t');
		if (b)
			*b++ = 0;
		unesc(a);
		if (b)
			unesc(b);
	}
	if (!strcmp(l, "status")) {
		if (state == ST_CONNECTED) {
			struct pb e = { .n = 0 };
			struct view r;

			if (!rpc(STA_AP_INFO, &e, &r))
				rssi_now = num(sub(r, 2), 5);
		}
		state_line(line, sizeof(line));
		client_send(c, line);
	} else if (state == ST_NODEV) {
		client_send(c, "error\tno%20Wi-Fi%20module\n");
	} else if (!strcmp(l, "results")) {
		send_scan(c);
	} else if (!strcmp(l, "scan")) {
		if (state == ST_CONNECTING)
			client_send(c, "error\tbusy%20connecting\n");
		else
			start_scan();
	} else if (!strcmp(l, "connect") && a && a[0] && strlen(a) <= 32) {
		n = net_find(a);
		if (b && strlen(b) > 64)
			client_send(c, "error\tpassword%20too%20long\n");
		else if (b && b[0] && strlen(b) < 8)
			client_send(c, "error\tpassword%20too%20short\n");
		else
			connect_to(a, b ? b : n ? n->psk : "", 0);
	} else if (!strcmp(l, "disconnect")) {
		drop_link();
		set_state(ST_IDLE, "");
	} else if (!strcmp(l, "forget") && a) {
		if (net_find(a)) {
			net_forget(a);
			conf_save();
		}
		if (state != ST_IDLE && !strcmp(want.ssid, a)) {
			drop_link();
			set_state(ST_IDLE, "");
		}
		send_scan(c);
	} else {
		client_send(c, "error\tbad%20command\n");
	}
}

static void client_read(struct client *c)
{
	ssize_t n = recv(c->fd, c->buf + c->n, sizeof(c->buf) - 1 - c->n, MSG_DONTWAIT);
	char *e;

	if (n <= 0) {
		if (!n || (errno != EAGAIN && errno != EINTR))
			client_drop(c);
		return;
	}
	c->n += n;
	c->buf[c->n] = 0;
	while (c->fd >= 0 && (e = strchr(c->buf, '\n'))) {
		char l[LINE];

		*e++ = 0;
		strcpy(l, c->buf);
		c->n -= e - c->buf;
		memmove(c->buf, e, c->n + 1);
		command(c, l);
	}
	if (c->n == sizeof(c->buf) - 1)
		client_drop(c);
}

static int sock_open(int server)
{
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	socklen_t len;
	int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);

	/* sun_path[0] stays 0: abstract, no file */
	snprintf(a.sun_path + 1, sizeof(a.sun_path) - 1, "%s", opt_sock);
	len = offsetof(struct sockaddr_un, sun_path) + 1 + strlen(opt_sock);
	if (s < 0 || (server ? bind(s, (void *)&a, len) || listen(s, 4) :
			       connect(s, (void *)&a, len))) {
		if (s >= 0)
			close(s);
		return -1;
	}
	return s;
}

static void client_accept(int ls)
{
	int fd = accept4(ls, NULL, NULL, SOCK_CLOEXEC), i;
	struct ucred cr;
	socklen_t n = sizeof(cr);

	if (fd < 0)
		return;
	/* root and login users; not the accounts of services */
	if (!getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cr, &n) &&
	    (!cr.uid || (cr.uid >= 1000 && cr.uid != 65534)))
		for (i = 0; i < MAX_CLIENT; i++)
			if (clients[i].fd < 0) {
				clients[i].fd = fd;
				clients[i].n = 0;
				return;
			}
	close(fd);
}

static void timers(void)
{
	int64_t t = now_ms();
	char ip[32];

	if (scanning && t > t_scan_limit) {
		logmsg("scan timeout");
		scanning = 0;
		auto_scan = 0;
		broadcast("scan-end\n");
		if (state == ST_IDLE && nnet)
			t_retry = t + 10000;
	}
	if (state == ST_CONNECTING && !t_retry && t > t_connect_limit) {
		rpc_simple(WIFI_DISCONNECT);
		disconnected(201);
	}
	if (state == ST_DHCP && t > t_ip) {
		t_ip = t + 300;
		get_ip(ip, sizeof(ip));
		if (ip[0]) {
			struct pb e = { .n = 0 };
			struct view r;

			if (!rpc(STA_AP_INFO, &e, &r))
				rssi_now = num(sub(r, 2), 5);
			set_state(ST_CONNECTED, "");
		}
	}
	if (t_retry && t > t_retry) {
		t_retry = 0;
		if (state == ST_CONNECTING) {
			try_connect();
		} else if (state == ST_IDLE) {
			auto_scan = 1;
			start_scan();
		}
	}
}

static void on_signal(int s)
{
	if (s != SIGCHLD)
		quit = 1;
}

static int dev_open(void)
{
	int i, fd;

	/* The C6 needs about 5 s after the power-on. */
	for (i = 0; i < 150 && !quit; i++) {
		fd = open(opt_dev, O_RDWR | O_NONBLOCK | O_CLOEXEC);
		if (fd >= 0)
			return fd;
		if (errno != ENOENT && errno != ENODEV && errno != ENXIO)
			logmsg("%s: %s", opt_dev, strerror(errno));
		usleep(100000);
	}
	return -1;
}

static int daemon_main(void)
{
	static uint8_t msg[sizeof(rx)];
	struct sigaction sa = { .sa_handler = on_signal };
	struct pollfd p[2 + MAX_CLIENT];
	struct view m;
	int ls, i, st;
	pid_t pid;

	for (i = 0; i < MAX_CLIENT; i++)
		clients[i].fd = -1;
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGCHLD, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);
	ls = sock_open(1);
	if (ls < 0) {
		logmsg("already running?");
		return 1;
	}
	conf_load();
	dev = dev_open();
	if (dev < 0)
		logmsg("no Stamp-AddOn C6 found");
	else if (c6_start())
		set_state(ST_NODEV, "the C6 does not answer");

	while (!quit) {
		for (i = 0; i < ndeferred; i++) {
			m.p = deferred[i].b;
			m.e = m.p + deferred[i].n;
			event(m);
		}
		ndeferred = 0;
		while (dev >= 0 && rx_frame(&m, msg, sizeof(msg)))
			event(m);
		if (ndeferred)
			continue;
		p[0] = (struct pollfd){ .fd = ls, .events = POLLIN };
		p[1] = (struct pollfd){ .fd = dev, .events = POLLIN };
		for (i = 0; i < MAX_CLIENT; i++)
			p[2 + i] = (struct pollfd){ .fd = clients[i].fd, .events = POLLIN };
		/* Sleep without wakeups when nothing is going on. */
		poll(p, 2 + MAX_CLIENT, state == ST_DHCP || scanning || t_retry ||
		     state == ST_CONNECTING ? 200 : -1);
		while ((pid = waitpid(-1, &st, WNOHANG)) > 0)
			if (pid == dhcp_pid) {
				dhcp_pid = 0;
				if (state == ST_DHCP || state == ST_CONNECTED)
					link_up(); /* udhcpc must not end */
			}
		if (p[1].revents && rx_fill(0) < 0) {
			logmsg("%s is gone", opt_dev);
			close(dev);
			dev = -1;
			link_down();
			set_state(ST_NODEV, "module lost");
		}
		if (p[0].revents)
			client_accept(ls);
		for (i = 0; i < MAX_CLIENT; i++)
			if (clients[i].fd >= 0 && p[2 + i].fd == clients[i].fd &&
			    p[2 + i].revents)
				client_read(&clients[i]);
		timers();
	}
	drop_link();
	return 0;
}

/* ---- wifictl ---- */

static const char *auth_name(int a)
{
	static const char *const n[] = {
		"open", "WEP", "WPA", "WPA2", "WPA/WPA2", "WPA2-EAP", "WPA3", "WPA2/WPA3",
	};

	return a >= 0 && a < 8 ? n[a] : a == 9 ? "OWE" : "other";
}

static int ctl_main(int argc, char **argv)
{
	char l[LINE], *f[7], a[128], b[256] = "", pw[80] = "", *s, *e;
	const char *cmd = argc > 1 ? argv[1] : "status";
	int fd, i, scan = !strcmp(cmd, "scan"), conn = !strcmp(cmd, "connect");
	struct termios t, t0;
	struct timeval tv = { .tv_sec = 90 };
	FILE *in;

	if (argc > 4 || (conn && argc < 3) || (!strcmp(cmd, "forget") && argc != 3) ||
	    !strstr(" status scan connect disconnect forget ", cmd)) {
		fprintf(stderr, "usage: wifictl [status | scan | connect SSID [PASSWORD] |"
			" disconnect | forget SSID]\n"
			"PASSWORD - asks for it (it does not show up in ps).\n"
			"A saved network needs no password.\n");
		return 2;
	}
	fd = sock_open(0);
	if (fd < 0) {
		fprintf(stderr, "wifictl: wifid is not running (rc-service wifid start)\n");
		return 1;
	}
	if (argc == 4 && !strcmp(argv[3], "-")) {
		fputs("Password: ", stderr);
		tcgetattr(0, &t0);
		t = t0;
		t.c_lflag &= ~ECHO;
		tcsetattr(0, TCSANOW, &t);
		if (!fgets(pw, sizeof(pw), stdin))
			pw[0] = 0;
		tcsetattr(0, TCSANOW, &t0);
		fputc('\n', stderr);
		pw[strcspn(pw, "\n")] = 0;
		argv[3] = pw;
	}
	esc(a, sizeof(a), argc > 2 ? argv[2] : "");
	if (argc > 3)
		esc(b, sizeof(b), argv[3]);
	i = snprintf(l, sizeof(l), "%s%s%s%s%s\n", cmd, argc > 2 ? "\t" : "", a,
		     argc > 3 ? "\t" : "", b);
	if (write(fd, l, i) != i)
		return 1;
	if (!strcmp(cmd, "forget"))
		return 0;
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	in = fdopen(fd, "r");
	while (in && fgets(l, sizeof(l), in)) {
		l[strcspn(l, "\n")] = 0;
		for (i = 0, s = l; i < 7; i++) {
			f[i] = s ? s : "";
			e = s ? strchr(s, '\t') : NULL;
			if (e)
				*e++ = 0;
			s = e;
		}
		for (i = 1; i < 7; i++)
			if (f[i][0])
				unesc(f[i]);
		if (!strcmp(f[0], "error")) {
			fprintf(stderr, "wifictl: %s\n", f[1]);
			return 1;
		}
		if (!strcmp(f[0], "ap") && scan)
			printf("%c %4s dBm  ch %-3s %-10s %s\n", f[5][0] == '1' ? '*' : ' ',
			       f[2], f[4], auth_name(atoi(f[3])), f[1]);
		if (!strcmp(f[0], "scan-end") && scan)
			return 0;
		if (!strcmp(f[0], "state") && !scan) {
			printf("%s", f[1]);
			if (f[2][0])
				printf(" \"%s\"", f[2]);
			if (f[3][0])
				printf(" %s %s dBm", f[3], f[4]);
			printf("%s%s\n", f[5][0] ? " - " : "", f[5]);
			fflush(stdout);
			if (!conn || !strcmp(f[1], "connected"))
				return 0;
			if (!strcmp(f[1], "failed"))
				return 1;
		}
	}
	fprintf(stderr, "wifictl: no answer\n");
	return 1;
}

int main(int argc, char **argv)
{
	const char *n = strrchr(argv[0], '/');
	int c;

	n = n ? n + 1 : argv[0];
	if (getenv("WIFID_SOCKET"))
		opt_sock = getenv("WIFID_SOCKET");
	if (!strcmp(n, "wifictl"))
		return ctl_main(argc, argv);
	while ((c = getopt(argc, argv, "d:c:i:t")) != -1) {
		switch (c) {
		case 'd': opt_dev = optarg; break;
		case 'c': opt_conf = optarg; break;
		case 'i': opt_if = optarg; break;
		case 't': opt_dry = 1; break;
		default:
			fprintf(stderr, "usage: wifid [-d DEVICE] [-c CONF] [-i IFACE] [-t]\n");
			return 2;
		}
	}
	return daemon_main();
}
