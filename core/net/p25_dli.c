// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 key loading on the radio's network address (p25_dli.h)
#include "config.h"
#if CONFIG_P25_KEYLOAD	// the whole file
#include <string.h>
#include "net/p25_dli.h"
#include "p25/p25_kmm.h"
#include "p25/p25_keystore.h"
#include "dmr/ipGateway.h"
#include "board.h"
#include "hal_time.h"

#define USB_WAIT_MS	20u	// a reply waits this long for the USB IN endpoint

static uint8_t reply[IPGW_UDP_PAYLOAD_MAX];
static uint32_t send_fail;

static void udp_in(bool air, uint32_t src, uint16_t sport, uint32_t dst, uint16_t dport, const uint8_t *data,
		   int length)
{
	(void)dst;
	(void)dport;
	if (air) {
		return;		// keys only from the USB link
	}
	int n = p25_kmm_dli(p25_keystore(), data, length, reply, (int)sizeof reply);
	if (n > 0) {
		// The fill program's socket is connected to our port: the reply goes from it to the port it sent from
		uint32_t t0 = hal_millis();
		while (!ipGatewayUdpSend(src, P25_DLI_PORT, sport, reply, n)) {
			if (board.netif == NULL || !board.netif->up() || (hal_millis() - t0) >= USB_WAIT_MS) {
				send_fail++;
				break;
			}
			hal_delay_ms(1);
			board.netif->tick(hal_millis());
		}
	}
	memset(reply, 0, sizeof reply);
}

void p25_dli_start(void)
{
	ipGatewayUdpBind(P25_DLI_PORT, udp_in);
}

void p25_dli_view(dl_text_t *t)
{
	const p25_kmm_stats_t *s = p25_kmm_stats();
	int teks, keks;
	p25_keystore_counts(&teks, &keks);
	dl_text(t, "p25_keyload.datagrams=%u\np25_keyload.bad=%u\np25_keyload.sessions=%u\np25_keyload.loaded=%u\n"
		   "p25_keyload.erased=%u\np25_keyload.refused=%u\np25_keyload.zeroized=%u\np25_keyload.send_fail=%u\n"
		   "p25_keyload.teks=%d\np25_keyload.keks=%d\n",
		(unsigned)s->datagrams, (unsigned)s->bad, (unsigned)s->sessions, (unsigned)s->keys_loaded,
		(unsigned)s->keys_erased, (unsigned)s->refused, (unsigned)s->zeroized, (unsigned)send_fail, teks, keks);
}
#endif
