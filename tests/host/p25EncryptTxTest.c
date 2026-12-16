// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 Phase 1 encrypted transmit (core/p25/p25_call.c with p25_crypt.c, docs/spec/p25-encryption.md 7): overs built by
// the call layer's transmit side and handed unit by unit to its receive side with the same key from the key store.
// The voice comes back whole; the header and each LDU2 carry the MI chain; the link control stays clear; a second,
// independent decryption with p25_crypt alone gives the same voice. Then the MI sequence our overs walk: no MI used
// twice, never 0, a reservation that must be saved before it is used, and an over that stops at its reservation's end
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
#define KID		0x2345u
#define TGID		4321u
#define SF_MAX		8
#define SF_FRAMES	(2 * P25_VOICE_FRAMES)
#define UNITS_MAX	(2 + 2 * SF_MAX)

static uint8_t key[32];

static void store_key(void)
{
	p25_key_item_t it = { .keyset = 1, .alg = P25_ALGID_AES256, .sln = 2, .key_id = KID, .len = 32 };
	uint8_t st;

	sim_flash_create(FLASH_SIZE, &map);
	CHECK(storage_init());
	codeplug_init();
	for (int i = 0; i < 32; i++)
		key[i] = (uint8_t)(0x1D * i + 7);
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

static void s_start(const p25_call_t *c, void *ctx) { (void)ctx; rx.starts++; rx.call = *c; }
static void s_update(const p25_call_t *c, void *ctx) { (void)ctx; rx.call = *c; }
static void s_end(void *ctx) { (void)ctx; rx.ends++; }
static void s_voice(const uint8_t imbe[P25_IMBE_BYTES], uint8_t errs, void *ctx)
{
	(void)errs;
	(void)ctx;
	if (rx.nvoice < SF_MAX * SF_FRAMES)
		memcpy(rx.voice[rx.nvoice++], imbe, P25_IMBE_BYTES);
}
static const p25_call_sink_t sink = { s_start, s_update, s_voice, s_end };

// The over as sent: its plain voice (silence fill included) and each unit off the air
static uint8_t plain[SF_MAX * SF_FRAMES][P25_IMBE_BYTES];
static int nplain;
static uint8_t units[UNITS_MAX][P25_UNIT_BYTES_MAX];
static uint8_t duids[UNITS_MAX];
static int nunits;

static const uint8_t silence[P25_IMBE_BYTES] = { 0xD8 };

static p25_call_tx_t t;
static p25_crypt_t tx_key;

// Begin an over to TGID; with mi != 0 encrypted from that MI, at most sf_max superframes
static bool tx_begin(p25_mi_t mi, uint32_t sf_max)
{
	p25_lc_t lc = { .lcf = P25_LCF_GROUP, .tgid = TGID, .src = 1234567 };
	p25_tx_crypt_t k = { .crypt = &tx_key, .kid = KID, .mi = mi, .sf_max = sf_max };

	p25_call_tx_begin(&t, NAC, &lc, P25_SS_UNKNOWN);
	if (mi == 0)
		return true;
	CHECK(p25_crypt_init(&tx_key, P25_ALGID_AES256, key, sizeof key));
	return p25_call_tx_encrypt(&t, &k);
}

// Send the over: nframes of random voice, then the end; every unit as it completes
static void tx_run(int nframes)
{
	int fed = 0;

	nplain = nunits = 0;
	for (int guard = 0; guard < 100000 && !p25_call_tx_done(&t); guard++) {
		uint16_t first, n;

		while (p25_call_tx_wants_voice(&t) && !t.ending) {
			if (fed == nframes) {
				// The end: the LDU in hand fills up with silence, which is sent (encrypted) too
				int before = t.nvoice;

				p25_call_tx_end(&t, silence);
				for (int f = before; f < t.nvoice && nplain < SF_MAX * SF_FRAMES; f++)
					memcpy(plain[nplain++], silence, P25_IMBE_BYTES);
				break;
			}
			if (nplain < SF_MAX * SF_FRAMES) {
				for (int b = 0; b < P25_IMBE_BYTES; b++)
					plain[nplain][b] = (uint8_t)rand();
				p25_call_tx_voice(&t, plain[nplain++]);
			}
			fed++;
		}
		n = p25_call_tx_ready(&t, &first);
		if (n == 0)
			continue;
		if (first + n == t.nsyms && nunits < UNITS_MAX) {
			uint16_t nac;

			memcpy(units[nunits], t.unit, P25_UNIT_BYTES_MAX);
			CHECK(p25_nid_get(t.unit, &nac, &duids[nunits]) >= 0 && nac == NAC);
			nunits++;
		}
		p25_call_tx_sent(&t, n);
	}
	CHECK(p25_call_tx_done(&t));
}

static p25_call_rx_t c;

static void rx_all(void)
{
	memset(&rx, 0, sizeof rx);
	p25_call_rx_init(&c, NAC, &sink, NULL);
	for (int i = 0; i < nunits; i++) {
		p25_rx_unit_t u = { .duid = duids[i], .nac = NAC, .air = units[i] };

		c.rx.unit(&u, c.rx.ctx);
	}
}

static bool zero(const uint8_t *p, size_t n)
{
	for (size_t i = 0; i < n; i++)
		if (p[i] != 0)
			return false;
	return true;
}

// An encrypted over comes back whole through the receive path, with every field the protocol asks for
static void test_round_trip(void)
{
	const p25_mi_t mi0 = 0x0F1E2D3C4B5A6978ull;
	const int nframes = 3 * SF_FRAMES + P25_VOICE_FRAMES + 5;	// the fourth superframe's LDU2 ends in silence
	uint8_t hdr[P25_HDR_BYTES], es[P25_ES_BYTES], lc[P25_LC_BYTES], lsd[2];
	p25_mi_t mi = mi0;
	int ldu2 = 0, lsd_zero = 0, nldu = 0;

	CHECK(tx_begin(mi0, 100));
	tx_run(nframes);
	CHECK(t.sf == 4);	// superframes begun: the over's use of the MI sequence
	CHECK(nunits == 2 + 2 * 4 && duids[0] == P25_DUID_HDU && duids[nunits - 1] == P25_DUID_TDU);
	CHECK(nplain == 4 * SF_FRAMES);

	// The header: the IV, the algorithm and key ID, the talk group
	CHECK(p25_hdu_get(units[0], hdr) >= 0);
	CHECK(p25_crypt_mi_from_air(hdr) == mi0 && hdr[8] == 0);
	CHECK(hdr[10] == P25_ALGID_AES256 && (hdr[11] << 8 | hdr[12]) == KID && (hdr[13] << 8 | hdr[14]) == TGID);

	// Each LDU1's link control is clear (P flag 0) and names the talk group; each LDU2 carries the next superframe's
	// MI. An independent decryption from the MIs computed here gives the plain voice
	p25_crypt_t check;

	CHECK(p25_crypt_init(&check, P25_ALGID_AES256, key, sizeof key));
	for (int i = 1; i < nunits - 1; i++) {
		bool is2 = duids[i] == P25_DUID_LDU2;
		int sf = (i - 1) / 2;

		CHECK(duids[i] == (is2 ? P25_DUID_LDU2 : P25_DUID_LDU1) && is2 == ((i - 1) % 2 == 1));
		if (!is2) {
			p25_lc_t l;

			if (sf > 0)
				mi = p25_crypt_mi_next(mi);
			CHECK(mi == p25_crypt_mi_advance(mi0, (uint32_t)sf) && mi != 0);
			p25_crypt_superframe(&check, mi);
			CHECK(p25_ldu_lc_get(units[i], lc) >= 0 && (lc[0] & 0x80) == 0);
			CHECK(p25_lc_parse(lc, &l) && l.lcf == P25_LCF_GROUP && l.tgid == TGID);
		} else {
			CHECK(p25_ldu_es_get(units[i], es) >= 0);
			CHECK(p25_crypt_mi_from_air(es) == p25_crypt_mi_next(mi));
			CHECK(es[9] == P25_ALGID_AES256 && (es[10] << 8 | es[11]) == KID);
			ldu2++;
		}
		CHECK(p25_ldu_lsd_get(units[i], lsd) >= 0);
		lsd_zero += lsd[0] == 0 && lsd[1] == 0;
		p25_crypt_lsd(&check, is2, lsd);
		CHECK(lsd[0] == 0 && lsd[1] == 0);	// the low speed data sent is 0, encrypted
		for (int f = 0; f < P25_VOICE_FRAMES; f++) {
			uint8_t v[P25_IMBE_BYTES];
			int n = sf * SF_FRAMES + (is2 ? P25_VOICE_FRAMES : 0) + f;

			p25_ldu_voice_get(units[i], (uint8_t)f, v);
			CHECK(memcmp(v, plain[n], sizeof v) != 0);	// encrypted on air
			p25_crypt_voice(&check, (uint8_t)((is2 ? P25_VOICE_FRAMES : 0) + f), v);
			CHECK(memcmp(v, plain[n], sizeof v) == 0);
		}
		nldu++;
	}
	CHECK(ldu2 == 4 && nldu == 8 && lsd_zero < nldu);
	p25_crypt_clear(&check);

	// The receive path with the key from the key store: every frame, the call's fields
	rx_all();
	CHECK(rx.starts == 1 && rx.ends == 1);
	CHECK(rx.call.algid == P25_ALGID_AES256 && rx.call.kid == KID && rx.call.have_lc && rx.call.lc.tgid == TGID);
	CHECK(rx.nvoice == nplain && c.stats.enc_dropped == 0 && c.stats.mi_resync == 0 && c.stats.sf_decrypted == 4);
	for (int n = 0; n < rx.nvoice && n < nplain; n++)
		CHECK(memcmp(rx.voice[n], plain[n], P25_IMBE_BYTES) == 0);

	// Late entry: from the first LDU2 on, the rest of the over
	memset(&rx, 0, sizeof rx);
	p25_call_rx_init(&c, NAC, &sink, NULL);
	for (int i = 2; i < nunits; i++) {
		p25_rx_unit_t u = { .duid = duids[i], .nac = NAC, .air = units[i] };

		c.rx.unit(&u, c.rx.ctx);
	}
	CHECK(rx.nvoice == nplain - SF_FRAMES);
	for (int n = 0; n < rx.nvoice; n++)
		CHECK(memcmp(rx.voice[n], plain[SF_FRAMES + n], P25_IMBE_BYTES) == 0);
	p25_crypt_clear(&tx_key);
}

// A clear over is unchanged: ALGID 0x80, no MI, voice as given
static void test_clear(void)
{
	uint8_t hdr[P25_HDR_BYTES], v[P25_IMBE_BYTES];

	CHECK(tx_begin(0, 0));
	tx_run(SF_FRAMES);
	CHECK(p25_hdu_get(units[0], hdr) >= 0 && hdr[10] == P25_ALGID_CLEAR && zero(hdr, 9));
	p25_ldu_voice_get(units[1], 0, v);
	CHECK(memcmp(v, plain[0], sizeof v) == 0);
	rx_all();
	CHECK(rx.call.crypt == P25_CRYPT_CLEAR && rx.nvoice == nplain);
}

// What an over can't be encrypted with is refused, and the over stays clear only as begun (the caller doesn't send it)
static void test_refused(void)
{
	p25_lc_t lc = { .lcf = P25_LCF_GROUP, .tgid = TGID };
	p25_crypt_t none;
	p25_tx_crypt_t k = { .crypt = &tx_key, .kid = KID, .mi = 1, .sf_max = 10 };

	memset(&none, 0, sizeof none);
	p25_call_tx_begin(&t, NAC, &lc, P25_SS_UNKNOWN);
	CHECK(!p25_call_tx_encrypt(&t, NULL));
	k.crypt = &none;
	CHECK(!p25_call_tx_encrypt(&t, &k) && t.crypt == NULL);	// no key loaded
	CHECK(p25_crypt_init(&tx_key, P25_ALGID_AES256, key, sizeof key));
	k.crypt = &tx_key;
	k.mi = 0;
	CHECK(!p25_call_tx_encrypt(&t, &k));			// no MI
	k.mi = 1;
	k.sf_max = 0;
	CHECK(!p25_call_tx_encrypt(&t, &k));			// no superframe left
	k.sf_max = 1;
	CHECK(p25_call_tx_encrypt(&t, &k));
	// Too late once a symbol went out
	p25_call_tx_begin(&t, NAC, &lc, P25_SS_UNKNOWN);
	p25_call_tx_sent(&t, 1);
	CHECK(!p25_call_tx_encrypt(&t, &k));
	p25_crypt_clear(&tx_key);
}

// An over at its reservation's end stops with a terminator, never going on in the clear
static void test_sf_max(void)
{
	CHECK(tx_begin(0x1234ull, 2));
	tx_run(6 * SF_FRAMES);
	CHECK(t.sf == 2 && nunits == 2 + 2 * 2 && duids[nunits - 1] == P25_DUID_TDU);
	for (int i = 1; i < nunits - 1; i++) {
		uint8_t es[P25_ES_BYTES];

		if (duids[i] == P25_DUID_LDU2)
			CHECK(p25_ldu_es_get(units[i], es) >= 0 && es[9] == P25_ALGID_AES256);
	}
	p25_crypt_clear(&tx_key);
}

// The superframe MIs an over of `used` superframes from mi puts on air (their AES inputs are MI(s) and MI(s+1))
static int over_mis(p25_mi_t mi, uint32_t used, p25_mi_t *out, int at)
{
	for (uint32_t s = 0; s <= used; s++) {
		out[at++] = mi;
		mi = p25_crypt_mi_next(mi);
	}
	return at;
}

static int cmp_mi(const void *a, const void *b)
{
	p25_mi_t x = *(const p25_mi_t *)a, y = *(const p25_mi_t *)b;

	return x < y ? -1 : x > y;
}

// The radio's MI sequence: seeded, reserved and saved before use, walked over by over without a repeat
static void test_sequence(void)
{
	static p25_mi_t seen[4096];
	const uint32_t uid[3] = { 0x11111111, 0x22222222, 0x33333333 };
	p25_mi_seq_t q;
	uint32_t max;
	int n = 0;

	// A seed depends on each input and is never 0; nothing is usable before a reservation is saved
	p25_mi_t s1 = p25_mi_seq_seed(key, uid, 1234, 5000);
	CHECK(s1 != 0 && s1 != p25_mi_seq_seed(key, uid, 1235, 5000) && s1 != p25_mi_seq_seed(key, uid, 1234, 5001));
	CHECK(s1 != p25_mi_seq_seed(key, NULL, 1234, 5000));
	p25_mi_seq_init(&q);
	CHECK(p25_mi_seq_take(&q, &max) == 0 && max == 0);	// no position
	CHECK(p25_mi_seq_reserve(&q) == 0);
	q.next = s1;
	CHECK(p25_mi_seq_take(&q, &max) == 0);			// no saved reservation
	p25_mi_t r = p25_mi_seq_reserve(&q);
	CHECK(r == p25_crypt_mi_advance(s1, P25_MI_SEQ_RESERVE) && q.left == 0);
	CHECK(p25_mi_seq_reserve(&q) == 0);			// one at a time
	p25_mi_seq_reserved(&q, r + 1);				// not the one asked: ignored
	CHECK(q.left == 0);
	p25_mi_seq_reserved(&q, r);
	CHECK(q.left == P25_MI_SEQ_RESERVE && q.end == r && q.pending == 0);

	// Overs of various lengths: each starts past the last, no AES input repeats
	p25_mi_t mi = 0;
	for (uint32_t over = 0; over < 40; over++) {
		uint32_t used = over % 7;	// 0: an over refused after taking its MI (its header MI still counts)

		p25_mi_t got = p25_mi_seq_take(&q, &max);

		CHECK(got != 0 && max == q.left);
		if (mi != 0)
			CHECK(got == mi);
		n = over_mis(got, used != 0 ? used : 1, seen, n);
		p25_mi_seq_settle(&q, used);
		mi = p25_crypt_mi_advance(got, used != 0 ? used : 1);
		CHECK(q.next == mi);
	}
	qsort(seen, (size_t)n, sizeof seen[0], cmp_mi);
	int dup = 0;
	for (int i = 1; i < n; i++)
		dup += seen[i] == seen[i - 1] ? 1 : 0;
	// Neighboring overs share one MI at their seam (the last over's MI(used) is the next one's MI(0)), never an AES
	// input pair: count the pairs instead
	CHECK(dup == 39);
	CHECK(seen[0] != 0);

	// An over never settled counts as having used the whole reservation
	uint32_t left = q.left;
	p25_mi_t a = p25_mi_seq_take(&q, &max);
	CHECK(a != 0 && max == left);
	CHECK(p25_mi_seq_take(&q, &max) == 0 && q.left == 0 && q.next == p25_crypt_mi_advance(a, left));

	// After a restart from the saved end: refused until a new reservation is saved, then past every MI sent
	p25_mi_seq_start(&q, r);
	CHECK(p25_mi_seq_take(&q, &max) == 0);
	p25_mi_t r2 = p25_mi_seq_reserve(&q);
	CHECK(r2 != 0);
	p25_mi_seq_reserved(&q, r2);
	p25_mi_t b = p25_mi_seq_take(&q, &max);
	CHECK(b == r && max == P25_MI_SEQ_RESERVE);
	// r is P25_MI_SEQ_RESERVE superframes past s1: past everything the overs above could use
	for (int i = 0; i < n; i++)
		CHECK(seen[i] != b);
	p25_mi_seq_settle(&q, 3);

	// Renewal: asked again once fewer than P25_MI_SEQ_LOW are left, not while an over is in progress
	q.left = P25_MI_SEQ_LOW;
	CHECK(p25_mi_seq_reserve(&q) == 0);
	q.left = P25_MI_SEQ_LOW - 1;
	p25_mi_seq_take(&q, &max);
	CHECK(p25_mi_seq_reserve(&q) == 0);
	p25_mi_seq_settle(&q, 10);
	p25_mi_t r3 = p25_mi_seq_reserve(&q);
	CHECK(r3 == p25_crypt_mi_advance(q.next, P25_MI_SEQ_RESERVE));
	p25_mi_seq_take(&q, &max);
	p25_mi_seq_settle(&q, 5);			// used while the save is in progress
	p25_mi_seq_drop_pending(&q);
	CHECK(q.pending == 0);
	r3 = p25_mi_seq_reserve(&q);
	p25_mi_seq_take(&q, &max);
	p25_mi_seq_settle(&q, 5);
	p25_mi_seq_reserved(&q, r3);
	CHECK(q.left == P25_MI_SEQ_RESERVE - 5);
}

int main(void)
{
	srand(25);
	store_key();
	test_round_trip();
	test_clear();
	test_refused();
	test_sf_max();
	test_sequence();
	if (failures) {
		printf("p25EncryptTxTest: %d failure(s)\n", failures);
		return 1;
	}
	printf("p25EncryptTxTest: all passed\n");
	return 0;
}
