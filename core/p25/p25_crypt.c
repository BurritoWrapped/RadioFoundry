// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 Phase 1 voice encryption, AES-256 (p25_crypt.h, docs/spec/p25-encryption.md)
#include "config.h"
#if CONFIG_P25_DECRYPT	// the whole file
#include <string.h>
#include "p25/p25.h"
#include "p25/p25_crypt.h"

_Static_assert(P25_CRYPT_LC_BYTES == P25_LC_BYTES, "p25_crypt.h LC size");
_Static_assert(FEC_IMBE_BYTES == P25_IMBE_BYTES, "p25_crypt.h voice frame size");

#define AES_BLOCK	16u
#define SF_BLOCKS	((P25_CRYPT_SF_OCTETS + AES_BLOCK - 1u) / AES_BLOCK)	// 14 used, after the discarded one

// Where each part of a superframe sits in its keystream (docs/spec/p25-encryption.md 4)
#define KS_LC		3u	// after 3 reserved octets
#define KS_VOICE_1	11u	// frames 0-7, 11 octets each
#define KS_LSD_1	99u
#define KS_FRAME_8	101u
#define KS_VOICE_2	112u	// frames 9-16: LDU2 starts here
#define KS_LSD_2	200u
#define KS_FRAME_17	202u

#define LCF_PROTECTED	0x80u	// LC octets 1-8 are encrypted only when the format's P flag is set

bool p25_crypt_supported(uint8_t alg)
{
	return alg == P25_ALGID_AES256;
}

unsigned p25_crypt_key_len(uint8_t alg)
{
	return alg == P25_ALGID_AES256 ? 32u : 0u;
}

bool p25_crypt_init(p25_crypt_t *c, uint8_t alg, const uint8_t *key, unsigned len)
{
	p25_crypt_clear(c);
	if (!p25_crypt_supported(alg) || len != p25_crypt_key_len(alg)) {
		return false;
	}
	c->alg = alg;
	aes256Init(&c->aes, key);
	return true;
}

void p25_crypt_clear(p25_crypt_t *c)
{
	memset(c, 0, sizeof *c);
}

p25_mi_t p25_crypt_mi_from_air(const uint8_t mi[9])
{
	p25_mi_t v = 0;
	for (unsigned i = 0; i < 8u; i++) {
		v = v << 8 | mi[i];	// MI(71) first; the ninth octet, MI(7)-MI(0), is reserved
	}
	return v;
}

void p25_crypt_mi_to_air(p25_mi_t mi, uint8_t out[9])
{
	for (unsigned i = 0; i < 8u; i++) {
		out[i] = (uint8_t)(mi >> (56u - 8u * i));
	}
	out[8] = 0;
}

// One LFSR shift: stage 1 is the least significant bit, stage 64 the most; the feedback into stage 1 is the sum of
// stages 15, 27, 38, 46, 62 and 64 (C(x) = 1 + x^15 + x^27 + x^38 + x^46 + x^62 + x^64)
static p25_mi_t lfsr_shift(p25_mi_t r)
{
	uint64_t fb = (r >> 14) ^ (r >> 26) ^ (r >> 37) ^ (r >> 45) ^ (r >> 61) ^ (r >> 63);
	return (r << 1) | (fb & 1u);
}

p25_mi_t p25_crypt_mi_next(p25_mi_t mi)
{
	for (unsigned i = 0; i < 64u; i++) {
		mi = lfsr_shift(mi);
	}
	return mi;
}

void p25_crypt_superframe(p25_crypt_t *c, p25_mi_t mi)
{
	// A 128-bit block needs 64 bits more than the MI: the register shifted 64 times more with the LFSR rule on its
	// right half leaves the MI on the left and the next MI on the right
	uint8_t reg[AES_BLOCK], out[AES_BLOCK];
	p25_mi_t next = p25_crypt_mi_next(mi);
	for (unsigned i = 0; i < 8u; i++) {
		reg[i] = (uint8_t)(mi >> (56u - 8u * i));
		reg[8u + i] = (uint8_t)(next >> (56u - 8u * i));
	}
	// OFB: the first output only primes the chain, the next 14 give the superframe's 213 octets
	aes256Encrypt(&c->aes, reg, out);
	for (unsigned b = 0; b < SF_BLOCKS; b++) {
		memcpy(reg, out, AES_BLOCK);
		aes256Encrypt(&c->aes, reg, out);
		unsigned at = b * AES_BLOCK;
		unsigned n = P25_CRYPT_SF_OCTETS - at < AES_BLOCK ? P25_CRYPT_SF_OCTETS - at : AES_BLOCK;
		memcpy(&c->ks[at], out, n);
	}
	memset(reg, 0, sizeof reg);
	memset(out, 0, sizeof out);
	c->ready = true;
}

static void xor_at(const p25_crypt_t *c, unsigned at, uint8_t *p, unsigned n)
{
	for (unsigned i = 0; i < n; i++) {
		p[i] ^= c->ks[at + i];
	}
}

void p25_crypt_voice(const p25_crypt_t *c, uint8_t frame, uint8_t imbe[P25_IMBE_BYTES])
{
	// Our frame layout (u0..u7, first bit first) is the protocol's octets w0..w10: a plain octet XOR
	unsigned at;
	if (!c->ready || frame >= 18u) {
		return;
	}
	if (frame < 8u) {
		at = KS_VOICE_1 + 11u * frame;
	} else if (frame == 8u) {
		at = KS_FRAME_8;
	} else if (frame < 17u) {
		at = KS_VOICE_2 + 11u * (frame - 9u);
	} else {
		at = KS_FRAME_17;
	}
	xor_at(c, at, imbe, P25_IMBE_BYTES);
}

void p25_crypt_lc(const p25_crypt_t *c, uint8_t lc[P25_LC_BYTES])
{
	// Octet 0, the format, stays clear: its P flag says whether the 64 bits after it are encrypted
	if (c->ready && (lc[0] & LCF_PROTECTED) != 0u) {
		xor_at(c, KS_LC, &lc[1], 8u);
	}
}

void p25_crypt_lsd(const p25_crypt_t *c, uint8_t lsd_n, uint8_t lsd[2])
{
	if (c->ready && lsd_n < 2u) {
		xor_at(c, lsd_n == 0u ? KS_LSD_1 : KS_LSD_2, lsd, 2u);
	}
}
#endif
