// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 key loading over UDP (core/p25/p25_kmm.c, core/p25/p25_keystore.c, docs/spec/p25-keyload.md) on the codeplug
// area of a simulated flash: both session control forms, the inventories a fill program asks for, traffic keys and a
// UKEK loaded, replaced and erased, keys sent encrypted refused, zeroize, and garbage in
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "p25/p25_kmm.h"
#include "p25/p25_keystore.h"
#include "codeplug/codeplug.h"
#include "codeplug/codeplug_kv.h"
#include "codeplug/codeplug_records.h"
#include "storage/storage.h"
#include "sim/sim_flash.h"

static int failures;

#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

void storage_lock(void) {}
void storage_unlock(void) {}

#define FLASH_SIZE	0x200000u
#define EE		0x000000u
#define FL		0x020000u

static const hal_flash_map_t map = {
	.settings_addr = 0x11000u, .settings_size = 0x8000u, .journal_addr = 0x19000u,
	.openfw_eeprom = EE, .openfw_flash = FL, .openfw_end = FLASH_SIZE,
	.calibration_addr = 0x10000u, .calibration_size = 0x200u,
};

static band_t bands[] = { { 136000000, 174000000, true }, { 400000000, 480000000, true } };

const board_t board = { .name = "test", .bands = bands, .band_count = 2, .power_count = 9, .flash = &sim_flash };

static void fresh(void)
{
	sim_flash_create(FLASH_SIZE, &map);
	CHECK(storage_init());
	codeplug_init();
	p25_kmm_reset_stats();
}

#define PRE	P25_DLI_PREAMBLE
#define HDR	P25_KMM_HDR

static uint8_t rx[600];
static int rx_len;

// A datagram as a fill program sends it: preamble with mfid, the KMM header (response wanted, RSIs all ones), body
static int send_kmm(uint8_t mfid, uint8_t id, const uint8_t *body, int n)
{
	uint8_t d[600];
	memset(d, 0, sizeof d);
	d[0] = 0x00;
	d[1] = mfid;
	d[2] = 0x80;
	uint8_t *k = d + PRE;
	k[0] = id;
	k[1] = (uint8_t)((n + 7) >> 8);
	k[2] = (uint8_t)(n + 7);
	k[3] = 0x80;
	memset(&k[4], 0xFF, 6);
	memcpy(k + HDR, body, (size_t)n);
	rx_len = p25_kmm_dli(p25_keystore(), d, (int)(PRE + HDR) + n, rx, (int)sizeof rx);
	return rx_len;
}

static uint8_t rx_id(void) { return rx[PRE]; }
static const uint8_t *rx_body(void) { return rx + PRE + HDR; }
static int rx_body_len(void) { return ((rx[PRE + 1] << 8) | rx[PRE + 2]) - 7; }

static void test_session(void)
{
	fresh();
	// MFID 0x90: Connect, BeginSession (key fill), then the end sequence
	uint8_t connect[] = { 0x01, 0x01, 0x01, 0x00 };
	CHECK(send_kmm(0x90, P25_KMM_SESSION, connect, sizeof connect) > 0);
	CHECK(rx[0] == 0x00 && rx[1] == 0x90 && rx[2] == 0x80);
	CHECK(rx_id() == P25_KMM_SESSION && rx_body_len() == 4);
	CHECK(rx_body()[0] == 0x01 && rx_body()[1] == 0x02 && rx_body()[2] == 0x02 && rx_body()[3] == 0);
	uint8_t begin[] = { 0x01, 0x08, 0x01, 0x01, 0x01 };
	CHECK(send_kmm(0x90, P25_KMM_SESSION, begin, sizeof begin) > 0);
	CHECK(rx_body_len() == 5 && rx_body()[1] == 0x09 && rx_body()[3] == 1 && rx_body()[4] == 0x01);
	uint8_t done[] = { 0x01, 0x03, 0x01, 0x00 };
	CHECK(send_kmm(0x90, P25_KMM_SESSION, done, sizeof done) > 0 && rx_body()[1] == 0x03);
	uint8_t end[] = { 0x01, 0x04, 0x01, 0x01, 0x01 };
	CHECK(send_kmm(0x90, P25_KMM_SESSION, end, sizeof end) > 0 && rx_body()[1] == 0x05 && rx_body()[4] == 0x01);
	uint8_t disc[] = { 0x01, 0x06, 0x01, 0x00 };
	CHECK(send_kmm(0x90, P25_KMM_SESSION, disc, sizeof disc) > 0 && rx_body()[1] == 0x07);
	// The standard form: ready request answered with ready general mode
	uint8_t ready[] = { 0x00, 0x01, 0x01 };
	CHECK(send_kmm(0x00, P25_KMM_SESSION, ready, sizeof ready) > 0);
	CHECK(rx[1] == 0x00 && rx_body_len() == 3 && rx_body()[0] == 0x00 && rx_body()[1] == 0x02 && rx_body()[2] == 0x02);
	CHECK(p25_kmm_stats()->sessions == 2);
}

// A Modify Key Command in the clear: count keys of klen octets, key i filled with fill + i
static int modify(uint8_t keyset, uint8_t alg, uint8_t klen, int count, const uint16_t *sln, const uint16_t *kid,
		  bool kek, bool erase, uint8_t fill)
{
	uint8_t b[512];
	int n = 0;
	b[n++] = 0x00;
	b[n++] = 0x00;
	b[n++] = 0x80;
	b[n++] = 0x00;
	b[n++] = 0x00;
	b[n++] = keyset;
	b[n++] = alg;
	b[n++] = klen;
	b[n++] = (uint8_t)count;
	for (int i = 0; i < count; i++) {
		b[n++] = (uint8_t)((kek ? 0x80 : 0) | (erase ? 0x20 : 0));
		b[n++] = (uint8_t)(sln[i] >> 8);
		b[n++] = (uint8_t)sln[i];
		b[n++] = (uint8_t)(kid[i] >> 8);
		b[n++] = (uint8_t)kid[i];
		memset(&b[n], fill + i, klen);
		n += klen;
	}
	return send_kmm(0x90, P25_KMM_MODIFY_KEY, b, n);
}

static bool ack_ok(int count)
{
	const uint8_t *b = rx_body();
	if (rx_id() != P25_KMM_REKEY_ACK || b[0] != P25_KMM_MODIFY_KEY || b[1] != count) {
		return false;
	}
	for (int i = 0; i < count; i++) {
		if (b[2 + 4 * i + 3] != P25_KMM_ST_OK) {
			return false;
		}
	}
	return true;
}

static int key_count(void)
{
	int teks, keks;
	p25_keystore_counts(&teks, &keks);
	return teks + keks;
}

static void test_load(void)
{
	fresh();
	// No keys yet: keyset 1 is offered
	uint8_t inv[] = { P25_INV_ACTIVE_KSET };
	CHECK(send_kmm(0x90, P25_KMM_INVENTORY_CMD, inv, 1) > 0);
	CHECK(rx_id() == P25_KMM_INVENTORY_RSP && rx_body_len() == 4 && rx_body()[2] == 1 && rx_body()[3] == 1);

	// Two AES-256 traffic keys into keyset 1
	uint16_t sln[] = { 1, 2 }, kid[] = { 0x1234, 0x1235 };
	CHECK(modify(1, 0x84, 32, 2, sln, kid, false, false, 0xA0) > 0 && ack_ok(2));
	CHECK(rx_body()[2] == 0x84 && rx_body()[3] == 0x12 && rx_body()[4] == 0x34);

	// The UKEK: a KEK in the KEK keyset
	uint16_t ksln[] = { 0xF001 }, kkid[] = { 0x0001 };
	CHECK(modify(P25_KEYSET_KEK, 0x84, 32, 1, ksln, kkid, true, false, 0xC0) > 0 && ack_ok(1));

	int teks, keks;
	p25_keystore_counts(&teks, &keks);
	CHECK(teks == 2 && keks == 1);

	// They live under one P25 key system the load made, as traffic keys of that system
	codeplug_system_t s;
	uint8_t blk[CODEPLUG_SYS_HDR];
	int sys = -1;
	for (int n = 0; n < 8 && sys < 0; n++) {
		if (codeplug_system((uint8_t)n, &s, blk, 0) >= 0 && s.type == P25_KEY_SYSTYPE) {
			sys = n;
		}
	}
	CHECK(sys >= 0 && strcmp(s.name, "P25 Keys") == 0 && (s.flags & CODEPLUG_SYS_TX) != 0);
	uint8_t rec[64];
	CHECK(codeplug_traffic_key((uint8_t)sys, 0x84, 0x1234, rec, sizeof rec) == 3 + 32);
	CHECK(rec[0] == 1 && rec[1] == 1 && rec[2] == 0 && rec[3] == 0xA0 && rec[34] == 0xA0);

	uint8_t key[32], alg = 0;
	uint16_t id = 0;
	CHECK(p25_keystore_kek(0, key, sizeof key, &alg, &id) == 32 && alg == 0x84 && id == 1 && key[0] == 0xC0);
	CHECK(p25_keystore_kek(0xF001, key, sizeof key, &alg, &id) == 32);
	CHECK(p25_keystore_kek(0xF002, key, sizeof key, &alg, &id) == -1);

	// The active keysets are the traffic keys' only
	CHECK(send_kmm(0x90, P25_KMM_INVENTORY_CMD, inv, 1) > 0 && rx_body_len() == 4 && rx_body()[3] == 1);

	// The key list, one record a reply: the marker walks it, and no key octet is in it
	uint8_t list[] = { P25_INV_ACTIVE_KEYS, 0, 0, 0, 0, 1 };
	int seen = 0;
	bool kek_seen = false;
	for (int guard = 0; guard < 10; guard++) {
		CHECK(send_kmm(0x90, P25_KMM_INVENTORY_CMD, list, sizeof list) > 0);
		const uint8_t *b = rx_body();
		int n = (b[4] << 8) | b[5];
		CHECK(rx_body_len() == 6 + 6 * n && n <= 1);
		for (int i = 0; i < rx_len; i++) {
			CHECK(rx[i] != 0xA0 && rx[i] != 0xA1 && rx[i] != 0xC0);
		}
		if (n == 1) {
			seen++;
			kek_seen = kek_seen || (b[6] == P25_KEYSET_KEK && b[7] == 0xF0 && b[8] == 0x01);
		}
		memcpy(&list[1], &b[1], 3);
		if (b[1] == 0 && b[2] == 0 && b[3] == 0) {
			break;
		}
	}
	CHECK(seen == 3 && kek_seen);

	// Tagging info: keyset 1 and the KEK keyset
	uint8_t tag[] = { P25_INV_KSET_TAGGING };
	CHECK(send_kmm(0x90, P25_KMM_INVENTORY_CMD, tag, 1) > 0 && rx_body_len() == 3 + 6 && rx_body()[2] == 2);

	// The same storage location again replaces the key
	uint16_t one[] = { 1 }, nid[] = { 0x2000 };
	CHECK(modify(1, 0x84, 32, 1, one, nid, false, false, 0xB0) > 0 && ack_ok(1));
	CHECK(key_count() == 3);
	CHECK(codeplug_traffic_key((uint8_t)sys, 0x84, 0x1234, rec, sizeof rec) == -1);
	CHECK(codeplug_traffic_key((uint8_t)sys, 0x84, 0x2000, rec, sizeof rec) == 35 && rec[3] == 0xB0);

	// Erase as a fill program sends it: DES-OFB placeholder, key ID 0xFFFF, the erase bit
	uint16_t eid[] = { 0xFFFF };
	CHECK(modify(1, 0x81, 8, 1, one, eid, false, true, 0xFF) > 0 && ack_ok(1));
	CHECK(key_count() == 2);
	CHECK(modify(1, 0x81, 8, 1, one, eid, false, true, 0xFF) > 0);
	CHECK(rx_id() == P25_KMM_REKEY_ACK && rx_body()[5] == P25_KMM_ST_NO_ITEM);
	CHECK(p25_kmm_stats()->keys_loaded == 4 && p25_kmm_stats()->keys_erased == 1);

	// Zeroize: every key gone, the system left for the next load
	CHECK(send_kmm(0x90, P25_KMM_ZEROIZE_CMD, NULL, 0) > 0 && rx_id() == P25_KMM_ZEROIZE_RSP && rx_body_len() == 0);
	CHECK(key_count() == 0);
	CHECK(p25_keystore_kek(0, key, sizeof key, &alg, &id) == -1);
}

static void test_refused(void)
{
	fresh();
	// Keys encrypted under a KEK: the wrap isn't supported, so nothing is stored
	uint8_t b[9 + 5 + 32];
	memset(b, 0, sizeof b);
	b[2] = 0x84;
	b[3] = 0x00;
	b[4] = 0x01;
	b[5] = 1;
	b[6] = 0x84;
	b[7] = 32;
	b[8] = 1;
	CHECK(send_kmm(0x90, P25_KMM_MODIFY_KEY, b, sizeof b) > 0);
	CHECK(rx_id() == P25_KMM_NAK && rx_body()[0] == P25_KMM_MODIFY_KEY && rx_body()[3] == P25_KMM_ST_NO_DECRYPT);
	CHECK(key_count() == 0);

	// A key of the wrong length for its algorithm, and the clear "algorithm"
	uint16_t sln[] = { 1 }, kid[] = { 7 };
	CHECK(modify(1, 0x84, 16, 1, sln, kid, false, false, 0x11) > 0);
	CHECK(rx_id() == P25_KMM_REKEY_ACK && rx_body()[5] == P25_KMM_ST_NOT_DONE);
	CHECK(modify(1, 0x80, 16, 1, sln, kid, false, false, 0x11) > 0 && rx_body()[5] == P25_KMM_ST_BAD_ALG_ID);
	CHECK(key_count() == 0);

	// A count that doesn't match the length
	b[2] = 0x80;
	b[8] = 2;
	CHECK(send_kmm(0x90, P25_KMM_MODIFY_KEY, b, sizeof b) > 0 && rx_id() == P25_KMM_NAK);

	// An unknown message, and an unknown MFID
	CHECK(send_kmm(0x90, 0x7E, NULL, 0) > 0 && rx_id() == P25_KMM_NAK && rx_body()[3] == P25_KMM_ST_BAD_MSG_ID);
	CHECK(send_kmm(0x42, P25_KMM_ZEROIZE_CMD, NULL, 0) > 0 && rx_body()[3] == P25_KMM_ST_BAD_MFID);

	// The identity inventories
	uint8_t kmf[] = { P25_INV_KMF_RSI }, mnp[] = { P25_INV_MNP }, rsi[] = { P25_INV_RSI_ITEMS };
	CHECK(send_kmm(0x90, P25_KMM_INVENTORY_CMD, kmf, 1) > 0 && rx_body_len() == 4);
	CHECK(send_kmm(0x90, P25_KMM_INVENTORY_CMD, mnp, 1) > 0 && rx_body_len() == 3);
	CHECK(send_kmm(0x90, P25_KMM_INVENTORY_CMD, rsi, 1) > 0 && rx_body_len() == 8 && rx_body()[2] == 1);
}

static void test_garbage(void)
{
	fresh();
	uint8_t d[600];
	// Too short, a later preamble version, a length past the datagram: no reply
	memset(d, 0, sizeof d);
	CHECK(p25_kmm_dli(p25_keystore(), d, 10, rx, sizeof rx) == 0);
	d[0] = 1;
	CHECK(p25_kmm_dli(p25_keystore(), d, 40, rx, sizeof rx) == 0);
	d[0] = 0;
	d[PRE + 1] = 0x01;
	CHECK(p25_kmm_dli(p25_keystore(), d, 40, rx, sizeof rx) == 0);
	CHECK(p25_kmm_stats()->bad == 3);
	// Random datagrams: never a reply past the buffer, never a crash
	srand(25);
	for (int i = 0; i < 20000; i++) {
		int n = rand() % (int)sizeof d;
		for (int j = 0; j < n; j++) {
			d[j] = (uint8_t)rand();
		}
		d[0] = 0;
		if (i & 1) {
			d[1] = 0x90;
			int body = n - (int)(PRE + HDR);
			if (body >= 0) {
				d[PRE + 1] = (uint8_t)((body + 7) >> 8);
				d[PRE + 2] = (uint8_t)(body + 7);
			}
		}
		int r = p25_kmm_dli(p25_keystore(), d, n, rx, sizeof rx);
		CHECK(r >= 0 && r <= (int)sizeof rx);
	}
}

int main(void)
{
	test_session();
	test_load();
	test_refused();
	test_garbage();
	if (failures) {
		printf("p25KeyloadTest: %d failures\n", failures);
		return 1;
	}
	printf("p25KeyloadTest: all passed\n");
	return 0;
}
