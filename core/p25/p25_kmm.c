// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 manual rekeying over UDP, the radio's side (p25_kmm.h, docs/spec/p25-keyload.md)
#include "config.h"
#if CONFIG_P25_KEYLOAD	// the whole file
#include <string.h>
#include "p25/p25_kmm.h"

#define DLI_VERSION	0x00u
#define MFID_STANDARD	0x00u
#define MFID_MOTOROLA	0x90u

// Session control: the standard body is version 0, opcode, source device; the MFID 0x90 one (version 1) adds a flag
// and an optional session type
#define SC_VERSION_STD	0x00u
#define SC_VERSION_90	0x01u
#define SC_DEVICE_MR	0x02u
enum {
	SC_READY_REQ = 0x01, SC_READY_GENERAL = 0x02,	// standard
	SC_CONNECT = 0x01, SC_CONNECT_ACK = 0x02,	// MFID 0x90
	SC_TRANSFER_DONE = 0x03, SC_END = 0x04, SC_END_ACK = 0x05, SC_DISCONNECT = 0x06, SC_DISCONNECT_ACK = 0x07,
	SC_BEGIN = 0x08, SC_BEGIN_ACK = 0x09,		// MFID 0x90
};

#define KEY_FMT_KEK	0x80u
#define KEY_FMT_ERASE	0x20u
#define MODIFY_HDR	9u	// decryption instruction (2), decryption ALGID, decryption key ID (2), keyset, ALGID,
				// key length, count
#define KEY_ITEM_HDR	5u	// format, SLN (2), key ID (2)
#define KEY_INFO_LEN	6u	// an active keys inventory record: keyset, SLN (2), ALGID, key ID (2)

static p25_kmm_stats_t st;

const p25_kmm_stats_t *p25_kmm_stats(void)
{
	return &st;
}

void p25_kmm_reset_stats(void)
{
	memset(&st, 0, sizeof st);
}

static uint16_t rd16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
static uint32_t rd24(const uint8_t *p) { return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2]; }
static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void wr24(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 16); p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)v; }

// A reply being built: the preamble and KMM header are written by finish once the body's length is known
typedef struct {
	uint8_t *out;
	int cap;
	uint8_t *body;
	int body_cap;
	uint8_t mfid;
	uint32_t to_rsi;
	uint32_t our_rsi;
} reply_t;

static int finish(const reply_t *r, uint8_t id, int body_len)
{
	uint8_t *p = r->out;
	memset(p, 0, P25_DLI_PREAMBLE);
	p[0] = DLI_VERSION;
	p[1] = r->mfid;
	p[2] = P25_ALGID_CLEAR_KMM;	// the reply goes in the clear: key ID and MI stay 0
	p += P25_DLI_PREAMBLE;
	p[0] = id;
	wr16(&p[1], (uint16_t)(body_len + 7));	// the length counts from the format octet
	p[3] = 0x00u;				// no response wanted
	wr24(&p[4], r->to_rsi);
	wr24(&p[7], r->our_rsi);
	return (int)(P25_DLI_PREAMBLE + P25_KMM_HDR) + body_len;
}

static int nak(const reply_t *r, uint8_t msg_id, uint8_t status)
{
	st.refused++;
	r->body[0] = msg_id;
	wr16(&r->body[1], 0);		// message number: this transport carries none
	r->body[3] = status;
	return finish(r, P25_KMM_NAK, 4);
}

static int session(const reply_t *r, const uint8_t *b, int n)
{
	if (n < 3) {
		return 0;
	}
	uint8_t op = b[1], ack;
	if (b[0] == SC_VERSION_90) {
		switch (op) {
		case SC_CONNECT: ack = SC_CONNECT_ACK; break;
		case SC_BEGIN: ack = SC_BEGIN_ACK; st.sessions++; break;
		case SC_TRANSFER_DONE: ack = SC_TRANSFER_DONE; break;
		case SC_END: ack = SC_END_ACK; break;
		case SC_DISCONNECT: ack = SC_DISCONNECT_ACK; break;
		default: return nak(r, P25_KMM_SESSION, P25_KMM_ST_NOT_DONE);
		}
		// The session type flag and type as the request had them: the fill device's parser wants them back
		bool typed = n >= 5 && b[3] != 0u;
		r->body[0] = SC_VERSION_90;
		r->body[1] = ack;
		r->body[2] = SC_DEVICE_MR;
		r->body[3] = typed ? 1u : 0u;
		if (typed) {
			r->body[4] = b[4];
		}
		return finish(r, P25_KMM_SESSION, typed ? 5 : 4);
	}
	if (b[0] != SC_VERSION_STD) {
		return nak(r, P25_KMM_SESSION, P25_KMM_ST_NOT_DONE);
	}
	switch (op) {
	case SC_READY_REQ: ack = SC_READY_GENERAL; st.sessions++; break;
	case SC_TRANSFER_DONE: ack = SC_TRANSFER_DONE; break;
	case SC_END: ack = SC_END_ACK; break;
	case SC_DISCONNECT: ack = SC_DISCONNECT_ACK; break;
	default: return nak(r, P25_KMM_SESSION, P25_KMM_ST_NOT_DONE);
	}
	r->body[0] = SC_VERSION_STD;
	r->body[1] = ack;
	r->body[2] = SC_DEVICE_MR;
	return finish(r, P25_KMM_SESSION, 3);
}

// The key length an algorithm needs, 0 for one this check doesn't know (any length up to P25_KMM_KEY_MAX then)
static unsigned alg_key_len(uint8_t alg)
{
	switch (alg) {
	case 0x81u: return 8u;		// DES-OFB
	case 0x83u: return 24u;		// triple DES
	case 0x84u: return 32u;		// AES-256
	case 0xAAu: return 5u;		// ADP (RC4, 40-bit)
	default: return 0u;
	}
}

static int modify_key(const p25_keystore_t *ks, const reply_t *r, const uint8_t *b, int n)
{
	if (n < (int)MODIFY_HDR) {
		return nak(r, P25_KMM_MODIFY_KEY, P25_KMM_ST_NOT_DONE);
	}
	// Keys encrypted under a KEK: the wrap isn't implemented, so nothing is stored
	if (b[0] != 0u || b[1] != 0u || b[2] != P25_ALGID_CLEAR_KMM) {
		return nak(r, P25_KMM_MODIFY_KEY, P25_KMM_ST_NO_DECRYPT);
	}
	uint8_t keyset = b[5], alg = b[6], klen = b[7], count = b[8];
	if (klen > P25_KMM_KEY_MAX) {
		return nak(r, P25_KMM_MODIFY_KEY, P25_KMM_ST_NOT_DONE);
	}
	if (count > P25_KMM_ITEMS_MAX) {
		return nak(r, P25_KMM_MODIFY_KEY, P25_KMM_ST_NO_MEMORY);
	}
	if (n != (int)MODIFY_HDR + (int)count * (int)(KEY_ITEM_HDR + klen) || 2 + 4 * (int)count > r->body_cap) {
		return nak(r, P25_KMM_MODIFY_KEY, P25_KMM_ST_NOT_DONE);
	}
	static p25_key_item_t items[P25_KMM_ITEMS_MAX];	// 640 octets: off the host link task's stack
	uint8_t status[P25_KMM_ITEMS_MAX];
	uint8_t pass[P25_KMM_ITEMS_MAX];		// index into items of each one the store sees
	int stored = 0;
	const uint8_t *p = b + MODIFY_HDR;
	unsigned need = alg_key_len(alg);
	for (unsigned i = 0; i < count; i++, p += KEY_ITEM_HDR + klen) {
		p25_key_item_t *it = &items[i];
		memset(it, 0, sizeof *it);
		it->keyset = keyset;
		it->alg = alg;
		it->kek = (p[0] & KEY_FMT_KEK) != 0u;
		it->erase = (p[0] & KEY_FMT_ERASE) != 0u;
		it->sln = rd16(&p[1]);
		it->key_id = rd16(&p[3]);
		status[i] = P25_KMM_ST_OK;
		if (!it->erase) {
			if (alg == P25_ALGID_CLEAR_KMM) {
				status[i] = P25_KMM_ST_BAD_ALG_ID;
			} else if (klen == 0u || (need != 0u && klen != need)) {
				status[i] = P25_KMM_ST_NOT_DONE;
			}
			it->len = klen;
			memcpy(it->key, &p[KEY_ITEM_HDR], klen);
		}
		if (status[i] == P25_KMM_ST_OK) {
			pass[stored++] = (uint8_t)i;
		}
	}
	if (stored > 0) {
		// The store takes the good items packed, its statuses come back in their order
		static p25_key_item_t packed[P25_KMM_ITEMS_MAX];
		uint8_t got[P25_KMM_ITEMS_MAX];
		for (int i = 0; i < stored; i++) {
			packed[i] = items[pass[i]];
		}
		ks->apply(packed, stored, got);
		for (int i = 0; i < stored; i++) {
			status[pass[i]] = got[i];
		}
		memset(packed, 0, sizeof packed);	// no key copy left behind
	}
	r->body[0] = P25_KMM_MODIFY_KEY;
	r->body[1] = count;
	uint8_t *q = &r->body[2];
	for (unsigned i = 0; i < count; i++, q += 4) {
		q[0] = alg;
		wr16(&q[1], items[i].key_id);
		q[3] = status[i];
		if (status[i] != P25_KMM_ST_OK) {
			st.refused++;
		} else if (items[i].erase) {
			st.keys_erased++;
		} else {
			st.keys_loaded++;
		}
	}
	memset(items, 0, sizeof items);
	return finish(r, P25_KMM_REKEY_ACK, 2 + 4 * (int)count);
}

// The distinct keysets of the traffic keys held, in the order first found, at most max
static int keysets(const p25_keystore_t *ks, uint8_t *out, int max, bool with_kek)
{
	int n = 0;
	p25_key_info_t k;
	for (int i = 0; ks->key_at(i, &k); i++) {
		if (k.kek && !with_kek) {
			continue;
		}
		bool seen = false;
		for (int j = 0; j < n; j++) {
			seen = seen || out[j] == k.keyset;
		}
		if (!seen && n < max) {
			out[n++] = k.keyset;
		}
	}
	return n;
}

static int inventory(const p25_keystore_t *ks, const reply_t *r, const uint8_t *b, int n)
{
	if (n < 1) {
		return nak(r, P25_KMM_INVENTORY_CMD, P25_KMM_ST_NOT_DONE);
	}
	uint8_t *o = r->body;
	o[0] = b[0];
	switch (b[0]) {
	case P25_INV_ACTIVE_KSET: {
		// Keyset 1 when no traffic key is held yet: the fill device loads into the first one listed
		int k = keysets(ks, &o[3], 16, false);
		if (k == 0) {
			o[3] = 1u;
			k = 1;
		}
		wr16(&o[1], (uint16_t)k);
		return finish(r, P25_KMM_INVENTORY_RSP, 3 + k);
	}
	case P25_INV_ACTIVE_KEYS: {
		if (n < 6) {
			return nak(r, P25_KMM_INVENTORY_CMD, P25_KMM_ST_NOT_DONE);
		}
		uint32_t marker = rd24(&b[1]);	// the index of the first key to list, 0 from the start
		int max = rd16(&b[4]);
		int room = (r->body_cap - 6) / (int)KEY_INFO_LEN;
		if (max > room) {
			max = room;
		}
		int count = 0;
		uint32_t next = 0;
		p25_key_info_t k;
		for (uint32_t i = marker; ks->key_at((int)i, &k); i++) {
			if (count == max) {
				next = i;	// more to come: the fill device asks again from here
				break;
			}
			uint8_t *e = &o[6 + count * (int)KEY_INFO_LEN];
			e[0] = k.keyset;
			wr16(&e[1], k.sln);
			e[3] = k.alg;
			wr16(&e[4], k.key_id);
			count++;
		}
		wr24(&o[1], next);
		wr16(&o[4], (uint16_t)count);
		return finish(r, P25_KMM_INVENTORY_RSP, 6 + count * (int)KEY_INFO_LEN);
	}
	case P25_INV_KSET_TAGGING: {
		// Each keyset held: format (bit 7 KEK keyset, no reserved or date fields, no name), keyset ID, reserved
		uint8_t ids[16];
		int k = keysets(ks, ids, 16, true);
		for (int i = 0; i < k; i++) {
			o[3 + 3 * i] = ids[i] == P25_KEYSET_KEK ? 0x80u : 0x00u;
			o[4 + 3 * i] = ids[i];
			o[5 + 3 * i] = 0u;
		}
		wr16(&o[1], (uint16_t)k);
		return finish(r, P25_KMM_INVENTORY_RSP, 3 + 3 * k);
	}
	case P25_INV_RSI_ITEMS:
		wr16(&o[1], 1);
		wr24(&o[3], ks->rsi);
		wr16(&o[6], 0);		// message number
		return finish(r, P25_KMM_INVENTORY_RSP, 8);
	case P25_INV_KMF_RSI:
		wr24(&o[1], ks->kmf_rsi);
		return finish(r, P25_KMM_INVENTORY_RSP, 4);
	case P25_INV_MNP:
		wr16(&o[1], ks->mnp);
		return finish(r, P25_KMM_INVENTORY_RSP, 3);
	default:
		return nak(r, P25_KMM_INVENTORY_CMD, P25_KMM_ST_NOT_DONE);
	}
}

int p25_kmm_dli(const p25_keystore_t *ks, const uint8_t *in, int len, uint8_t *out, int cap)
{
	// The longest reply: a full rekey acknowledgment or key list fits a body of this many octets
	if (cap < (int)(P25_DLI_PREAMBLE + P25_KMM_HDR) + 2 + 4 * (int)P25_KMM_ITEMS_MAX) {
		return 0;
	}
	if (len < (int)(P25_DLI_PREAMBLE + P25_KMM_HDR) || in[0] != DLI_VERSION) {
		st.bad++;
		return 0;
	}
	st.datagrams++;
	const uint8_t *k = in + P25_DLI_PREAMBLE;
	int body_len = (int)rd16(&k[1]) - 7;
	if (body_len < 0 || (int)(P25_DLI_PREAMBLE + P25_KMM_HDR) + body_len > len) {
		st.bad++;
		return 0;
	}
	reply_t r = {
		.out = out, .cap = cap,
		.body = out + P25_DLI_PREAMBLE + P25_KMM_HDR,
		.body_cap = cap - (int)(P25_DLI_PREAMBLE + P25_KMM_HDR),
		.mfid = in[1],
		.to_rsi = rd24(&k[7]),
		.our_rsi = ks->rsi,
	};
	const uint8_t *b = k + P25_KMM_HDR;
	if (in[1] != MFID_STANDARD && in[1] != MFID_MOTOROLA) {
		r.mfid = MFID_STANDARD;
		return nak(&r, k[0], P25_KMM_ST_BAD_MFID);
	}
	switch (k[0]) {
	case P25_KMM_SESSION:
		return session(&r, b, body_len);
	case P25_KMM_INVENTORY_CMD:
		return inventory(ks, &r, b, body_len);
	case P25_KMM_MODIFY_KEY:
		return modify_key(ks, &r, b, body_len);
	case P25_KMM_ZEROIZE_CMD:
		if (!ks->zeroize()) {
			return nak(&r, P25_KMM_ZEROIZE_CMD, P25_KMM_ST_NOT_DONE);
		}
		st.zeroized++;
		return finish(&r, P25_KMM_ZEROIZE_RSP, 0);
	default:
		return nak(&r, k[0], P25_KMM_ST_BAD_MSG_ID);
	}
}
#endif
