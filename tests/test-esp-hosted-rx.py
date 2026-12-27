#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Host test: SDIO frame splitting of src/drivers/net/esp-hosted (2.x and 3.x)."""

from __future__ import annotations

from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
DRV = ROOT / "src" / "drivers" / "net" / "esp-hosted"

HARNESS = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32;
#define le16_to_cpu(x) (x)
#define min_t(t, a, b) ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
#define NET_IP_ALIGN 2
#define __KERNEL_TEST__
static int errors;
#define esp_err(...) (errors++)
#include "adapter.h"
@DEFINES@
struct sk_buff { u8 *data; u32 len; struct sk_buff *next; };
struct q { struct sk_buff *head, **tail; };
struct esp_sdio_context {
	struct q rx_q; u32 slave_rx_buf_size, e2h_aggr_size, rx_carry;
	u8 *rx_aggr_buf; bool proto2;
};
static struct sk_buff *esp_sdio_alloc_skb(u32 n)
{
	struct sk_buff *s = calloc(1, sizeof(*s));
	s->data = malloc(n);
	return s;
}
static void skb_reserve(struct sk_buff *s, u32 n) { (void)s; (void)n; }
static void skb_put_data(struct sk_buff *s, const void *d, u32 n)
{ memcpy(s->data, d, n); s->len = n; }
static void skb_queue_tail(struct q *q, struct sk_buff *s)
{ *q->tail = s; q->tail = &s->next; }
@CODE@
static u8 stream[4 << 20];
static u32 sent, seen, rnd = 1;
static u32 r32(void) { return rnd = rnd * 1103515245 + 12345, rnd >> 8; }

/* A frame like the C6 makes it. n = 0: init event of the given version */
static u32 frame(u8 *p, u32 n, int v3, u32 id)
{
	struct esp_payload_header *h = (void *)p;
	static const u8 tlv2[] = { 0x22, 24, 0x12,1,13, 0x18,1,1, 0x11,1,13, 0x13,1,0,
		0x15,1,20, 0x14,1,20, 0x17,4,1,12,2,0 };
	static const u8 tlv3[] = { 0x22, 16, 0x12,1,13, 0x17,4,0,1,3,0, 0x1b,5,0,0,31,0,31 };
	u32 i;

	memset(h, 0, sizeof(*h));
	h->offset = sizeof(*h);
	h->seq_num = id;
	if (!n) {
		n = v3 ? sizeof(tlv3) : sizeof(tlv2);
		h->if_type = ESP_PRIV_IF;
		h->priv_pkt_type = ESP_PACKET_TYPE_EVENT;
		memcpy(p + 12, v3 ? tlv3 : tlv2, n);
	} else {
		h->if_type = ESP_STA_IF;
		for (i = 0; i < n; i++)
			p[12 + i] = id * 7 + i;
	}
	h->len = n;
	n += 12;
	if (v3)
		while (n & 3)
			p[n++] = 0;
	return n;
}

static void check(struct esp_sdio_context *c)
{
	struct sk_buff *s;

	while ((s = c->rx_q.head)) {
		struct esp_payload_header *h = (void *)s->data;
		u32 i;

		assert(h->seq_num == (u16)seen);
		assert(s->len == h->len + 12u);
		if (h->if_type == ESP_STA_IF)
			for (i = 0; i < h->len; i++)
				assert(s->data[12 + i] == (u8)(seen * 7 + i));
		seen++;
		c->rx_q.head = s->next;
		free(s->data);
		free(s);
	}
	c->rx_q.tail = &c->rx_q.head;
}

int main(void)
{
	int v3, round;

	for (v3 = 0; v3 < 2; v3++)
		for (round = 0; round < 300; round++) {
			/* own allocation: the sanitizer sees any overrun */
			struct esp_sdio_context c = { .proto2 = round & 1,
				.rx_aggr_buf = malloc(ESP_RX_ALLOC_SIZE) };
			u32 done = 0, len;

			c.rx_q.tail = &c.rx_q.head;
			sent = seen = 0;
			while (sent < 200) {
				/* a burst of the C6 between two reads */
				u32 burst = 1 + r32() % 20, end = 0;

				done = 0;
				while (burst--) {
					u32 n = !sent ? 0 : r32() % 3 ? 1 + r32() % 1524 : 1 + r32() % 60;

					if (v3 && end + 1540 > ESP_RX_BUFFER_SIZE)
						break;
					end += frame(stream + end, n, v3, sent++);
				}
				while (done < end) {
					u8 *start = c.rx_aggr_buf + (c.proto2 ? ESP2_BUF_SIZE : 0);

					len = end - done;
					if (len > (c.proto2 ? ESP2_RX_READ_MAX : ESP_RX_BUFFER_SIZE))
						len = c.proto2 ? ESP2_RX_READ_MAX : ESP_RX_BUFFER_SIZE;
					memcpy(start, stream + done, len);
					done += len;
					split_frames(&c, start - c.rx_carry, len + c.rx_carry);
					check(&c);
				}
				assert(!c.rx_carry && seen == sent);
				assert(c.proto2 == !v3);
			}
			assert(!errors);
			free(c.rx_aggr_buf);
		}
	/* noise must neither overrun a buffer nor hang */
	for (round = 0; round < 20000; round++) {
		struct esp_sdio_context c = { .proto2 = round & 1,
			.rx_aggr_buf = malloc(ESP_RX_ALLOC_SIZE) };
		u8 *start = c.rx_aggr_buf + (c.proto2 ? ESP2_BUF_SIZE : 0);
		u32 i, len = 1 + r32() % 4000;

		c.rx_q.tail = &c.rx_q.head;
		for (i = 0; i < len; i++)
			start[i] = r32();
		if (round % 3) {
			start[2] = r32() % 64; start[3] = 0; start[4] = 12; start[5] = 0;
		}
		split_frames(&c, start, len);
		assert(c.rx_carry < ESP2_BUF_SIZE);
		while (c.rx_q.head) {
			struct sk_buff *s = c.rx_q.head;

			c.rx_q.head = s->next;
			free(s->data);
			free(s);
		}
		free(c.rx_aggr_buf);
	}
	return 0;
}
"""


def function(text: str, name: str) -> str:
    m = re.search(r"^static void " + name + r"\(.*?^}\n", text, re.S | re.M)
    assert m, name
    return m.group()


def main() -> int:
    sdio = (DRV / "esp_sdio.c").read_text()
    decl = (DRV / "esp_sdio_decl.h").read_text()
    defines = "\n".join(re.findall(
        r"^#define (?:ESP2_\w+|ESP_RX_ALLOC_SIZE|ESP_RX_BUFFER_SIZE)\s.*$", decl, re.M))
    code = function(sdio, "detect_wire_format") + function(sdio, "split_frames")
    with tempfile.TemporaryDirectory() as d:
        src, exe = Path(d) / "t.c", Path(d) / "t"
        src.write_text(HARNESS.replace("@DEFINES@", defines).replace("@CODE@", code))
        subprocess.run(["cc", "-O1", "-g", "-Wall", "-Wextra", "-Wno-address-of-packed-member",
                        "-fsanitize=address,undefined", "-fno-sanitize=alignment",
                        "-fno-sanitize-recover=all", f"-I{DRV}", str(src), "-o", str(exe)],
                       check=True)
        subprocess.run([str(exe)], check=True, timeout=60)
    print("PASS: ESP-Hosted 2.x and 3.x frames, cut frames and noise")
    return 0


if __name__ == "__main__":
    sys.exit(main())
