// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 Phase 1 voice encryption, the block encryption protocol (TIA-102.AAAD, docs/spec/p25-encryption.md): the MI
// sequence, the OFB keystream of a superframe and where its octets go. AES-256 (ALGID 0x84) only for now. No RTOS
// calls, no allocation: the receive path owns one p25_crypt_t per call
#ifndef RFOUNDRY_P25_CRYPT_H
#define RFOUNDRY_P25_CRYPT_H

#include <stdint.h>
#include <stdbool.h>
#include "fec/imbe_frame.h"	// FEC_IMBE_BYTES, our voice frame (P25_IMBE_BYTES)
#include "dmr/dmrAes.h"		// the AES-256 block cipher

#define P25_ALGID_AES256	0x84u
#define P25_CRYPT_SF_OCTETS	213u	// encrypted octets in a superframe: reserved 3, LC 8, IMBE 18 x 11, LSD 4
#define P25_CRYPT_KEY_MAX	32u
#define P25_CRYPT_LC_BYTES	9u	// P25_LC_BYTES: p25.h includes this header, so not from there

// The MI as the protocol uses it: bits MI(71)..MI(8) of the air field, MI(71) the most significant. Never 0
typedef uint64_t p25_mi_t;

typedef struct {
	uint8_t alg;
	aes256_ctx_t aes;
	uint8_t ks[P25_CRYPT_SF_OCTETS];	// the superframe's keystream, the discarded first block already skipped
	bool ready;				// ks holds a superframe's keystream
} p25_crypt_t;

// Whether this build decrypts alg, and the key length it needs (0 when it doesn't)
bool p25_crypt_supported(uint8_t alg);
unsigned p25_crypt_key_len(uint8_t alg);

// Load a key: false when alg isn't supported or len is wrong. Clears any keystream
bool p25_crypt_init(p25_crypt_t *c, uint8_t alg, const uint8_t *key, unsigned len);
// Forget the key and keystream (zeroed)
void p25_crypt_clear(p25_crypt_t *c);

// The MI from the 9 air octets (HDU or LDU2 encryption sync, MI(71) first), and back (the last octet 0)
p25_mi_t p25_crypt_mi_from_air(const uint8_t mi[9]);
void p25_crypt_mi_to_air(p25_mi_t mi, uint8_t out[9]);
// The next superframe's MI: the LFSR shifted 64 times
p25_mi_t p25_crypt_mi_next(p25_mi_t mi);

// The keystream of the superframe this MI starts (the header's MI for the first, the previous LDU2's for the rest)
void p25_crypt_superframe(p25_crypt_t *c, p25_mi_t mi);

// XOR the superframe's keystream onto its parts in place, in our layouts (p25.h). An LC is changed only when its
// format octet's P flag (bit 7) says octets 1-8 are encrypted. frame: 0-17 over the superframe,
// LDU1's 9 then LDU2's 9. lsd: 0 the LDU1 pair, 1 the LDU2 pair. Encrypt and decrypt are the same operation
void p25_crypt_voice(const p25_crypt_t *c, uint8_t frame, uint8_t imbe[FEC_IMBE_BYTES]);
void p25_crypt_lc(const p25_crypt_t *c, uint8_t lc[P25_CRYPT_LC_BYTES]);
void p25_crypt_lsd(const p25_crypt_t *c, uint8_t lsd_n, uint8_t lsd[2]);

// The MI n superframes on (p25_crypt_mi_next n times)
p25_mi_t p25_crypt_mi_advance(p25_mi_t mi, uint32_t n);

// --- Our overs' MIs (docs/spec/p25-encryption.md 7.1) ---
// OFB repeats its keystream whenever an AES input comes back, and superframe s of an over uses MI(s) and MI(s+1), so
// overs that meet on the LFSR's sequence share keystream. The radio's overs therefore walk one sequence, every key:
// the next over starts at the MI after its last superframe. Positions are used only inside a reservation saved
// before it is needed (p25_mi_seq_reserve), so a restart starts past every position sent. As the DMR AES sequence
// (dmrAes.h), on the 64-bit P25 LFSR
#define P25_MI_SEQ_RESERVE	16384u	// superframes a saved reservation covers (49 minutes of talk)
#define P25_MI_SEQ_LOW		(P25_MI_SEQ_RESERVE / 2u)	// renew below this many left

typedef struct {
	p25_mi_t next;		// the MI of the next over, 0 = no position yet (never seeded, or not loaded)
	p25_mi_t end;		// the last saved reservation's end, 0 = none
	p25_mi_t tx_mi;		// the over in progress (p25_mi_seq_take), 0 = none
	p25_mi_t pending;	// a reservation the caller is saving (p25_mi_seq_reserve), 0 = none
	uint32_t left;		// superframes from next inside the saved reservation (0: TX refused)
	uint32_t pending_used;	// superframes used since the pending reservation was made
} p25_mi_seq_t;

void p25_mi_seq_init(p25_mi_seq_t *q);
// After a restart: the reservation saved last (0 = none). The sequence goes on from there once a new one is saved
void p25_mi_seq_start(p25_mi_seq_t *q, p25_mi_t saved);
// The first position of a radio that has none: 8 bytes of CBC-MAC under key over (uid, own ID, uptime), so radios
// sharing a key start at unrelated places. Never 0
p25_mi_t p25_mi_seq_seed(const uint8_t key[P25_CRYPT_KEY_MAX], const uint32_t uid[3], uint32_t own_id,
			 uint32_t now_ms);
// The MI of a new over, 0 = none usable (no position or no saved reservation left). *max: the superframes it may
// use. One over at a time: one not settled counts as having used the whole reservation
p25_mi_t p25_mi_seq_take(p25_mi_seq_t *q, uint32_t *max);
// The over in progress ended after `used` superframes (a partly sent one counted): the position moves past them
void p25_mi_seq_settle(p25_mi_seq_t *q, uint32_t used);
// The reservation to save now, 0 = none needed (enough left, an over in progress, or no position): the MI
// P25_MI_SEQ_RESERVE superframes past next. Once it is durably saved, p25_mi_seq_reserved makes it usable
p25_mi_t p25_mi_seq_reserve(p25_mi_seq_t *q);
void p25_mi_seq_reserved(p25_mi_seq_t *q, p25_mi_t saved);
// The saving failed or was abandoned: asked again by the next p25_mi_seq_reserve
void p25_mi_seq_drop_pending(p25_mi_seq_t *q);

#endif
