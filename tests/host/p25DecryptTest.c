// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 Phase 1 voice decryption in the receive path (core/p25/p25_call.c, docs/spec/p25-encryption.md): calls built
// unit by unit as a transmitter sends them, voice encrypted with p25_crypt, the key in the key store
// (core/p25/p25_keystore.c) on a simulated flash. Decrypted voice, late entry, no key, an MI the transmitter changed,
// a lost LDU2, a protected link control, and the state zeroed at the call's end
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "p25/p25.h"
#include "p25/p25_crypt.h"
#include "p25/p25_keystore.h"
#include "codeplug/codeplug.h"
#include "storage/storage.h"
#include "sim/sim_flash.h"

static int failures;

#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

void storage_lock(void) {}
void storage_unlock(void) {}

#define FLASH_SIZE	0x200000u

static const hal_flash_map_t map = {
	.settings_addr = 0x11000u, .settings_size = 0x8000u, .journal_addr = 0x19000u,
	.openfw_eeprom = 0x000000u, .openfw_flash = 0x020000u, .openfw_end = FLASH_SIZE,
	.calibration_addr = 0x10000u, .calibration_size = 0x200u,
};

static band_t bands[] = { { 136000000, 174000000, true }, { 400000000, 480000000, true } };

const board_t board = { .name = "test", .bands = bands, .band_count = 2, .power_count = 9, .flash = &sim_flash };

#define NAC		0x293u
#define KID		0x1234u
#define SF_MAX		6
#define SF_FRAMES	(2 * P25_VOICE_FRAMES)

static uint8_t key[32];

static void store_key(void)
{
	p25_key_item_t it = { .keyset = 1, .alg = P25_ALGID_AES256, .sln = 1, .key_id = KID, .len = 32 };
	uint8_t st;

	sim_flash_create(FLASH_SIZE, &map);
	CHECK(storage_init());
	codeplug_init();
	for (int i = 0; i < 32; i++)
		key[i] = (uint8_t)(0x11 * i + 3);
	memcpy(it.key, key, sizeof key);
	p25_keystore()->apply(&it, 1, &st);
	CHECK(st == P25_KMM_ST_OK);
}

// What the receiver handed on
static struct {
	int starts, ends;
	p25_call_t call;
	uint8_t voice[SF_MAX * SF_FRAMES][P25_IMBE_BYTES];
	int nvoice;
} rx;

static void s_start(const p25_call_t *c, void *ctx) { rx.starts++; rx.call = *c; }
static void s_update(const p25_call_t *c, void *ctx) { rx.call = *c; }
static void s_end(void *ctx) { rx.ends++; }
static void s_voice(const uint8_t imbe[P25_IMBE_BYTES], uint8_t errs, void *ctx)
{
	if (rx.nvoice < SF_MAX * SF_FRAMES)
		memcpy(rx.voice[rx.nvoice++], imbe, P25_IMBE_BYTES);
}
static const p25_call_sink_t sink = { s_start, s_update, s_voice, s_end };

// The transmitter's side: the plain voice of each superframe and the MI that keys it
static uint8_t plain[SF_MAX][SF_FRAMES][P25_IMBE_BYTES];
static p25_mi_t sf_mi[SF_MAX];

typedef struct {
	int nsf;
	bool header;
	int first_unit;		// units before this one are not received: 0 HDU, 1 the first LDU1, 2 its LDU2 ...
	int lost_unit;		// this unit is not received (-1 none)
	int jump_sf;		// from this superframe the transmitter starts a new MI sequence (-1 none)
	uint16_t kid;
	bool protected_lc;	// the link control is encrypted (P flag)
} call_cfg_t;

static uint8_t unit[P25_UNIT_BYTES_MAX];
static int unit_no;

static void deliver(p25_call_rx_t *c, const call_cfg_t *cfg, uint8_t duid)
{
	p25_rx_unit_t u = { .duid = duid, .nac = NAC, .air = unit };
	int n = unit_no++;

	if (n < cfg->first_unit || n == cfg->lost_unit)
		return;
	c->rx.unit(&u, c->rx.ctx);
}

static void send_call(p25_call_rx_t *c, const call_cfg_t *cfg)
{
	static p25_crypt_t tx;
	uint8_t hdr[P25_HDR_BYTES], es[P25_ES_BYTES], lc[P25_LC_BYTES], lsd[2] = { 0, 0 };
	p25_lc_t l = { .lcf = P25_LCF_GROUP, .tgid = 4321, .src = 7654321 };

	unit_no = cfg->header ? 0 : 1;
	sf_mi[0] = 0x0123456789ABCDEFull;
	for (int s = 1; s < cfg->nsf; s++)
		sf_mi[s] = s == cfg->jump_sf ? 0x0FEDCBA987654321ull : p25_crypt_mi_next(sf_mi[s - 1]);
	for (int s = 0; s < cfg->nsf; s++)
		for (int f = 0; f < SF_FRAMES; f++)
			for (int b = 0; b < P25_IMBE_BYTES; b++)
				plain[s][f][b] = (uint8_t)rand();
	CHECK(p25_crypt_init(&tx, P25_ALGID_AES256, key, sizeof key));

	if (cfg->header) {
		memset(hdr, 0, sizeof hdr);
		p25_crypt_mi_to_air(sf_mi[0], hdr);
		hdr[10] = P25_ALGID_AES256;
		hdr[11] = (uint8_t)(cfg->kid >> 8);
		hdr[12] = (uint8_t)cfg->kid;
		hdr[13] = (uint8_t)(l.tgid >> 8);
		hdr[14] = (uint8_t)l.tgid;
		p25_unit_begin(unit, P25_HDU_SYMS, NAC, P25_DUID_HDU, P25_SS_UNKNOWN);
		p25_hdu_put(unit, hdr);
		deliver(c, cfg, P25_DUID_HDU);
	}
	for (int s = 0; s < cfg->nsf; s++) {
		p25_crypt_superframe(&tx, sf_mi[s]);
		for (int ldu = 0; ldu < 2; ldu++) {
			uint8_t duid = ldu ? P25_DUID_LDU2 : P25_DUID_LDU1;

			p25_unit_begin(unit, P25_LDU_SYMS, NAC, duid, P25_SS_UNKNOWN);
			if (!ldu) {
				p25_lc_build(&l, lc);
				if (cfg->protected_lc) {
					lc[0] |= 0x80;
					p25_crypt_lc(&tx, lc);
				}
				p25_ldu_lc_put(unit, lc);
			} else {
				// The next superframe's MI (the last LDU2's too: the one after the call)
				p25_mi_t next = s + 1 < cfg->nsf ? sf_mi[s + 1] : p25_crypt_mi_next(sf_mi[s]);

				p25_crypt_mi_to_air(next, es);
				es[9] = P25_ALGID_AES256;
				es[10] = (uint8_t)(cfg->kid >> 8);
				es[11] = (uint8_t)cfg->kid;
				p25_ldu_es_put(unit, es);
			}
			p25_ldu_lsd_put(unit, lsd);
			for (int f = 0; f < P25_VOICE_FRAMES; f++) {
				uint8_t v[P25_IMBE_BYTES];
				int n = ldu * P25_VOICE_FRAMES + f;

				memcpy(v, plain[s][n], sizeof v);
				p25_crypt_voice(&tx, (uint8_t)n, v);
				p25_ldu_voice_put(unit, (uint8_t)f, v);
			}
			deliver(c, cfg, duid);
		}
	}
	p25_unit_begin(unit, P25_TDU_SYMS, NAC, P25_DUID_TDU, P25_SS_UNKNOWN);
	deliver(c, cfg, P25_DUID_TDU);
	p25_crypt_clear(&tx);
}

static p25_call_rx_t c;

static void start(void)
{
	memset(&rx, 0, sizeof rx);
	p25_call_rx_init(&c, NAC, &sink, NULL);
}

// The frames received equal superframes from..nsf-1 of the plain voice, whole
static bool voice_is(int from_sf, int nsf, int skip_ldu2_of)
{
	int k = 0;

	for (int s = from_sf; s < nsf; s++)
		for (int f = 0; f < SF_FRAMES; f++) {
			if (s == skip_ldu2_of && f >= P25_VOICE_FRAMES)
				continue;
			if (k >= rx.nvoice || memcmp(rx.voice[k++], plain[s][f], P25_IMBE_BYTES) != 0)
				return false;
		}
	return k == rx.nvoice;
}

static bool zeroed(const void *p, size_t n)
{
	const uint8_t *b = p;

	for (size_t i = 0; i < n; i++)
		if (b[i] != 0)
			return false;
	return true;
}

static void test_header(void)
{
	call_cfg_t cfg = { .nsf = 3, .header = true, .lost_unit = -1, .jump_sf = -1, .kid = KID };

	start();
	send_call(&c, &cfg);
	CHECK(rx.starts == 1 && rx.ends == 1);
	CHECK(rx.call.algid == P25_ALGID_AES256 && rx.call.kid == KID && rx.call.crypt == P25_CRYPT_ON);
	CHECK(rx.nvoice == 3 * SF_FRAMES && voice_is(0, 3, -1));
	CHECK(c.stats.sf_decrypted == 3 && c.stats.enc_dropped == 0 && c.stats.mi_resync == 0);
	// The call's key and keystream are gone with it
	CHECK(!c.active && c.mi == 0 && zeroed(&c.crypt, sizeof c.crypt));
}

static void test_late(void)
{
	// The receiver comes in at the first LDU2: its voice can't be decrypted (its MI was in the header), the
	// superframes after it can
	call_cfg_t cfg = { .nsf = 3, .header = true, .first_unit = 2, .lost_unit = -1, .jump_sf = -1, .kid = KID };

	start();
	send_call(&c, &cfg);
	CHECK(rx.starts == 1 && rx.call.late && rx.call.crypt == P25_CRYPT_ON);
	CHECK(rx.nvoice == 2 * SF_FRAMES && voice_is(1, 3, -1));
	CHECK(c.stats.enc_dropped == P25_VOICE_FRAMES && c.stats.sf_decrypted == 2);
}

static void test_no_key(void)
{
	call_cfg_t cfg = { .nsf = 2, .header = true, .lost_unit = -1, .jump_sf = -1, .kid = KID + 1 };

	start();
	send_call(&c, &cfg);
	CHECK(rx.starts == 1 && rx.call.crypt == P25_CRYPT_NO_KEY && rx.nvoice == 0);
	CHECK(c.stats.enc_dropped == 2 * SF_FRAMES && c.stats.sf_decrypted == 0);
}

static void test_mi_jump(void)
{
	// The transmitter starts a new MI sequence at superframe 2: the LDU2 before it says so, and the receiver follows
	call_cfg_t cfg = { .nsf = 4, .header = true, .lost_unit = -1, .jump_sf = 2, .kid = KID };

	start();
	send_call(&c, &cfg);
	CHECK(rx.nvoice == 4 * SF_FRAMES && voice_is(0, 4, -1));
	CHECK(c.stats.mi_resync == 1 && c.stats.sf_decrypted == 4);
}

static void test_lost_ldu2(void)
{
	// Superframe 1's LDU2 (unit 4: HDU, LDU1, LDU2, LDU1, LDU2) is lost: superframe 2 is keyed by the MI predicted
	call_cfg_t cfg = { .nsf = 3, .header = true, .lost_unit = 4, .jump_sf = -1, .kid = KID };

	start();
	send_call(&c, &cfg);
	CHECK(rx.nvoice == 3 * SF_FRAMES - P25_VOICE_FRAMES && voice_is(0, 3, 1));
}

static void test_protected_lc(void)
{
	call_cfg_t cfg = { .nsf = 2, .header = true, .lost_unit = -1, .jump_sf = -1, .kid = KID, .protected_lc = true };

	start();
	send_call(&c, &cfg);
	CHECK(rx.call.have_lc && rx.call.lc.tgid == 4321 && rx.call.lc.src == 7654321);
	CHECK(voice_is(0, 2, -1));
}

int main(void)
{
	srand(25);
	store_key();
	test_header();
	test_late();
	test_no_key();
	test_mi_jump();
	test_lost_ldu2();
	test_protected_lc();
	if (failures) {
		printf("p25DecryptTest: %d failures\n", failures);
		return 1;
	}
	printf("p25DecryptTest: all passed\n");
	return 0;
}
