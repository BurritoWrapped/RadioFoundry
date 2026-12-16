// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// A conventional P25 voice call (p25.h): on receive, the units of p25_rx.c become a call with its fields and its
// voice frames in order; on transmit, the units are built and released symbol by symbol. Clause numbers are
// TIA-102.BAAA-A's.

#include "p25.h"

#include <string.h>
#if CONFIG_P25_DECRYPT
#include "p25_keystore.h"
#endif

// ── Receive ──
static void call_start(p25_call_rx_t *c, const p25_rx_unit_t *u, bool late)
{
	memset(&c->call, 0, sizeof c->call);
	c->call.nac = u->nac;
	c->call.late = late;
	c->call.algid = P25_ALGID_CLEAR;
	c->call.rssi_dbm = u->rssi_dbm;
	c->active = true;
	c->stats.calls++;
}

// Encryption (TIA-102.AAAD 5.2): the header's MI starts the first superframe, and each LDU2 carries the MI of the
// superframe after its own. The call's algorithm and key ID came in or changed: its key is (re)loaded
static void crypt_key(p25_call_rx_t *c)
{
	c->call.crypt = c->call.algid == P25_ALGID_CLEAR ? P25_CRYPT_CLEAR : P25_CRYPT_NO_KEY;
#if CONFIG_P25_DECRYPT
	uint8_t key[P25_CRYPT_KEY_MAX];
	int n;

	p25_crypt_clear(&c->crypt);
	c->mi = 0;
	if (c->call.crypt == P25_CRYPT_CLEAR || !p25_crypt_supported(c->call.algid) || c->key == NULL)
		return;
	n = c->key(c->call.algid, c->call.kid, key, sizeof key);
	if (n > 0 && p25_crypt_init(&c->crypt, c->call.algid, key, (unsigned)n))
		c->call.crypt = P25_CRYPT_WAIT;
	memset(key, 0, sizeof key);
#endif
}

#if CONFIG_P25_DECRYPT
// The keystream of the superframe mi starts, its LDU1 next. A zero MI marks no encryption sync: none
static void crypt_superframe(p25_call_rx_t *c, p25_mi_t mi)
{
	c->next_ldu = P25_DUID_LDU1;
	if (c->call.crypt != P25_CRYPT_WAIT && c->call.crypt != P25_CRYPT_ON)
		return;
	c->mi = mi;
	if (mi == 0) {
		c->call.crypt = P25_CRYPT_WAIT;
		return;
	}
	p25_crypt_superframe(&c->crypt, mi);
	c->call.crypt = P25_CRYPT_ON;
}
#endif

static void call_end(p25_call_rx_t *c)
{
#if CONFIG_P25_DECRYPT
	p25_crypt_clear(&c->crypt);
	c->mi = 0;
#endif
	if (!c->active)
		return;
	c->active = false;
	if (c->sink->end)
		c->sink->end(c->ctx);
}

static void on_unit(const p25_rx_unit_t *u, void *ctx)
{
	p25_call_rx_t *c = ctx;
	uint8_t buf[P25_HDR_BYTES];
	bool fresh = false, changed = false;
#if CONFIG_P25_DECRYPT
	p25_mi_t mi_rx = 0;	// an LDU2's MI, 0 = none read
#endif

	c->stats.units++;
	if (p25_unit_sys_no_tx(u))
		c->stats.sys_no_tx++;
#if CONFIG_P25_TRUNK
	if (c->sink->unit)
		c->sink->unit(u, c->ctx);
#endif
	switch (u->duid) {
	case P25_DUID_HDU:
		// A header opens a call, also on top of one whose terminator was missed
		call_end(c);
		call_start(c, u, false);
		fresh = true;
		if (p25_hdu_get(u->air, buf) >= 0) {
			c->call.have_alg = true;
			c->call.algid = buf[10];
			c->call.kid = (uint16_t)(buf[11] << 8 | buf[12]);
			c->call.lc.mfid = buf[9];
			c->call.lc.tgid = (uint16_t)(buf[13] << 8 | buf[14]);
			crypt_key(c);
#if CONFIG_P25_DECRYPT
			crypt_superframe(c, p25_crypt_mi_from_air(buf));	// the IV: the first superframe's
#endif
		}
		break;
	case P25_DUID_LDU1:
	case P25_DUID_LDU2:
		if (!c->active) {
			call_start(c, u, true);
			fresh = true;
		}
		if (u->duid == P25_DUID_LDU1) {
			uint8_t raw[P25_LC_BYTES];
			p25_lc_t lc;

#if CONFIG_P25_DECRYPT
			// An LDU1 where an LDU2 was due: that LDU2 was lost, and with it this superframe's MI: predicted
			if (c->call.crypt == P25_CRYPT_ON && c->next_ldu == P25_DUID_LDU2)
				crypt_superframe(c, p25_crypt_mi_next(c->mi));
#endif
			int got = p25_ldu_lc_get(u->air, raw);

#if CONFIG_P25_DECRYPT
			// A protected link control (P flag): its octets 1-8 decrypted first, then read as a clear one. Without
			// the keystream the flag stays and the format isn't one we read
			if (got >= 0 && c->call.crypt == P25_CRYPT_ON && (raw[0] & 0x80u)) {
				p25_crypt_lc(&c->crypt, raw);
				raw[0] &= 0x7Fu;
			}
#endif
			if (got < 0) {
				c->stats.lc_fail++;
			} else if (p25_lc_parse(raw, &lc)) {
				if (!c->call.have_lc || memcmp(&lc, &c->call.lc, sizeof lc))
					changed = true;
				c->call.lc = lc;
				c->call.have_lc = true;
			}
		} else {
			uint8_t es[P25_ES_BYTES];

			if (p25_ldu_es_get(u->air, es) < 0) {
				c->stats.es_fail++;
			} else {
				uint16_t kid = (uint16_t)(es[10] << 8 | es[11]);
				bool key = !c->call.have_alg || es[9] != c->call.algid || kid != c->call.kid;

				if (key)
					changed = true;
				c->call.have_alg = true;
				c->call.algid = es[9];
				c->call.kid = kid;
				if (key)
					crypt_key(c);
#if CONFIG_P25_DECRYPT
				mi_rx = p25_crypt_mi_from_air(es);
#endif
			}
		}
		break;
	case P25_DUID_TDU:
	case P25_DUID_TDULC:
		call_end(c);
		return;
	default:
		return;
	}
	if (u->rssi_dbm)
		c->call.rssi_dbm = u->rssi_dbm;
	if (fresh) {
		if (c->sink->start)
			c->sink->start(&c->call, c->ctx);
	} else if (changed && c->sink->update) {
		c->sink->update(&c->call, c->ctx);
	}
	if (u->duid == P25_DUID_HDU)
		return;
	// Encrypted voice without its keystream decodes to noise: it stays here. (A late entry learns the algorithm
	// with its first LDU2; an LDU1 before that is taken as clear, as a call without encryption sync is)
	bool play = c->call.crypt == P25_CRYPT_CLEAR;
#if CONFIG_P25_DECRYPT
	uint8_t first = u->duid == P25_DUID_LDU2 ? P25_VOICE_FRAMES : 0;	// the superframe's frame number
	bool decrypt = c->call.crypt == P25_CRYPT_ON;
	play = play || decrypt;
#endif
	if (!play)
		c->stats.enc_dropped += P25_VOICE_FRAMES;
	for (uint8_t n = 0; play && n < P25_VOICE_FRAMES; n++) {
		uint8_t imbe[P25_IMBE_BYTES];
		int errs = p25_ldu_voice_get(u->air, n, imbe);

		c->stats.voice++;
		c->stats.voice_bits += (uint32_t)P25_VOICE_ERRS_TOTAL(errs);
		if (P25_VOICE_ERRS_BAD(errs))
			c->stats.voice_bad++;
#if CONFIG_P25_DECRYPT
		if (decrypt)
			p25_crypt_voice(&c->crypt, (uint8_t)(first + n), imbe);
#endif
		if (c->sink->voice)
			c->sink->voice(imbe, (uint8_t)errs, c->ctx);
	}
#if CONFIG_P25_DECRYPT
	if (u->duid == P25_DUID_LDU1) {
		c->next_ldu = P25_DUID_LDU2;
	} else if (c->call.crypt == P25_CRYPT_WAIT || c->call.crypt == P25_CRYPT_ON) {
		// The next superframe: the MI this LDU2 brought, else the one predicted from this superframe's
		p25_mi_t want = c->mi != 0 ? p25_crypt_mi_next(c->mi) : 0;

		if (decrypt)
			c->stats.sf_decrypted++;
		if (mi_rx != 0 && want != 0 && mi_rx != want)
			c->stats.mi_resync++;
		crypt_superframe(c, mi_rx != 0 ? mi_rx : want);
	}
#endif
}

static void on_lost(void *ctx)
{
	call_end(ctx);
}

void p25_call_rx_init(p25_call_rx_t *c, uint16_t nac, const p25_call_sink_t *sink, void *ctx)
{
	memset(c, 0, sizeof *c);
	c->sink = sink;
	c->ctx = ctx;
#if CONFIG_P25_DECRYPT
	c->key = p25_keystore_tek;
#endif
	// (on_unit's context is c; the framer's is c->rx, the same address)
	p25_rx_init(&c->rx, nac, on_unit, on_lost, c);
}

// ── Transmit ──
enum { TX_HDU, TX_LDU1, TX_LDU2, TX_TERM, TX_DONE };

static void tx_unit(p25_call_tx_t *t, uint8_t state)
{
	t->state = state;
	t->sent = 0;
	t->nvoice = 0;
#if CONFIG_P25_DECRYPT
	// An encrypted over at the end of its MI reservation: a terminator in place of the next superframe
	if (state == TX_LDU1 && t->crypt != NULL && t->sf >= t->sf_max) {
		state = TX_TERM;
		t->state = state;
		t->ending = true;
	}
#endif
	if (state == TX_HDU) {
		uint8_t hdr[P25_HDR_BYTES] = { 0 };	// no message indicator: clear voice

		hdr[10] = P25_ALGID_CLEAR;
#if CONFIG_P25_DECRYPT
		if (t->crypt != NULL) {
			// The IV: the first superframe's MI, with the algorithm and key ID (AAAD 5.2)
			p25_crypt_mi_to_air(t->mi, hdr);
			hdr[10] = t->alg;
			hdr[11] = (uint8_t)(t->kid >> 8);
			hdr[12] = (uint8_t)t->kid;
		}
#endif
		hdr[13] = (uint8_t)(t->tgid >> 8);
		hdr[14] = (uint8_t)t->tgid;
		t->nsyms = t->ready = P25_HDU_SYMS;
		p25_unit_begin(t->unit, t->nsyms, t->nac, P25_DUID_HDU, t->ss);
		p25_hdu_put(t->unit, hdr);
	} else if (state == TX_LDU1 || state == TX_LDU2) {
		uint8_t lsd[2] = { 0, 0 };

		// Nothing of an LDU goes out before its first voice frame: an end that comes first sends the terminator
		// right after the LDU before (8.2.2), not an LDU of silence
		t->nsyms = P25_LDU_SYMS;
		t->ready = 0;
		p25_unit_begin(t->unit, t->nsyms, t->nac, state == TX_LDU1 ? P25_DUID_LDU1 : P25_DUID_LDU2, t->ss);
		if (state == TX_LDU1) {
#if CONFIG_P25_DECRYPT
			// A superframe starts: the header's MI for the first, the MI the LDU2 before sent for the rest
			if (t->crypt != NULL) {
				if (t->sf != 0)
					t->mi = p25_crypt_mi_next(t->mi);
				p25_crypt_superframe(t->crypt, t->mi);
				t->sf++;
			}
#endif
			p25_ldu_lc_put(t->unit, t->lc);	// clear (P flag 0): the talk group stays visible
		} else {
			uint8_t es[P25_ES_BYTES] = { 0 };

			es[9] = P25_ALGID_CLEAR;
#if CONFIG_P25_DECRYPT
			if (t->crypt != NULL) {
				// The next superframe's MI (AAAD 5.2): a late entry needs nothing before it
				p25_crypt_mi_to_air(p25_crypt_mi_next(t->mi), es);
				es[9] = t->alg;
				es[10] = (uint8_t)(t->kid >> 8);
				es[11] = (uint8_t)t->kid;
			}
#endif
			p25_ldu_es_put(t->unit, es);
		}
#if CONFIG_P25_DECRYPT
		if (t->crypt != NULL)
			p25_crypt_lsd(t->crypt, state == TX_LDU2, lsd);
#endif
		p25_ldu_lsd_put(t->unit, lsd);
	} else if (state == TX_TERM) {
		t->nsyms = t->ready = P25_TDU_SYMS;
		p25_unit_begin(t->unit, t->nsyms, t->nac, P25_DUID_TDU, t->ss);
	} else {
		t->nsyms = t->ready = 0;
	}
}

void p25_call_tx_begin(p25_call_tx_t *t, uint16_t nac, const p25_lc_t *lc, uint8_t ss)
{
	memset(t, 0, sizeof *t);
	t->nac = nac;
	t->ss = ss;
	t->tgid = lc->lcf == P25_LCF_GROUP ? lc->tgid : 0;
	p25_lc_build(lc, t->lc);
	tx_unit(t, TX_HDU);
}

#if CONFIG_P25_DECRYPT
bool p25_call_tx_encrypt(p25_call_tx_t *t, const p25_tx_crypt_t *k)
{
	t->crypt = NULL;
	if (k == NULL || k->crypt == NULL || !p25_crypt_supported(k->crypt->alg) || k->mi == 0 || k->sf_max == 0 ||
	    t->state != TX_HDU || t->sent != 0)
		return false;
	t->crypt = k->crypt;
	t->alg = k->crypt->alg;
	t->kid = k->kid;
	t->mi = k->mi;
	t->sf = 0;
	t->sf_max = k->sf_max;
	tx_unit(t, TX_HDU);	// again, with the encryption sync
	return true;
}
#endif

uint16_t p25_call_tx_ready(const p25_call_tx_t *t, uint16_t *first)
{
	*first = t->sent;
	return (uint16_t)(t->ready - t->sent);
}

void p25_call_tx_sent(p25_call_tx_t *t, uint16_t n)
{
	t->sent = (uint16_t)(t->sent + n);
	if (t->sent < t->nsyms || t->state == TX_DONE)
		return;
	switch (t->state) {
	case TX_HDU:
		tx_unit(t, t->ending ? TX_TERM : TX_LDU1);
		break;
	case TX_LDU1:
		// A terminator may follow either LDU (8.2.2)
		tx_unit(t, t->ending ? TX_TERM : TX_LDU2);
		break;
	case TX_LDU2:
		tx_unit(t, t->ending ? TX_TERM : TX_LDU1);
		break;
	default:
		tx_unit(t, TX_DONE);
		break;
	}
}

bool p25_call_tx_wants_voice(const p25_call_tx_t *t)
{
	return (t->state == TX_LDU1 || t->state == TX_LDU2) && t->nvoice < P25_VOICE_FRAMES;
}

void p25_call_tx_voice(p25_call_tx_t *t, const uint8_t imbe[P25_IMBE_BYTES])
{
	if (!p25_call_tx_wants_voice(t))
		return;
#if CONFIG_P25_DECRYPT
	if (t->crypt != NULL) {
		uint8_t v[P25_IMBE_BYTES];

		memcpy(v, imbe, sizeof v);
		p25_crypt_voice(t->crypt, (uint8_t)((t->state == TX_LDU2 ? P25_VOICE_FRAMES : 0) + t->nvoice), v);
		p25_ldu_voice_put(t->unit, t->nvoice, v);
		t->nvoice++;
		t->ready = p25_ldu_voice_sym(t->nvoice);
		return;
	}
#endif
	p25_ldu_voice_put(t->unit, t->nvoice, imbe);
	t->nvoice++;
	t->ready = p25_ldu_voice_sym(t->nvoice);
}

void p25_call_tx_end(p25_call_tx_t *t, const uint8_t silence[P25_IMBE_BYTES])
{
	t->ending = true;
	// An LDU without a voice frame yet has nothing of it on air: not sent at all
	if ((t->state == TX_LDU1 || t->state == TX_LDU2) && t->nvoice == 0) {
		tx_unit(t, TX_TERM);
		return;
	}
	while (p25_call_tx_wants_voice(t))
		p25_call_tx_voice(t, silence);
}

bool p25_call_tx_done(const p25_call_tx_t *t)
{
	return t->state == TX_DONE;
}

#if CONFIG_P25_TRUNK
void p25_call_tx_single(p25_call_tx_t *t, uint16_t nsyms)
{
	// As a terminator: the unit goes out whole, then the transmission is done
	t->state = TX_TERM;
	t->ending = true;
	t->nvoice = 0;
	t->nsyms = t->ready = nsyms;
	t->sent = 0;
}
#endif
