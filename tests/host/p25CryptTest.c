// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 Phase 1 AES-256 voice encryption (core/p25/p25_crypt.c, docs/spec/p25-encryption.md) against the examples of
// TIA-102.AAAD: the MI sequence (table 3-1), the AES input register and keystream (annex C.4) and the ciphertext of
// the example superframe's first LDU; then the superframe's octet accounting, the LC's P flag, the voice octets
// against the protocol's word grouping (table 5-4), and a round trip.
//
// The values come from an OCR copy of the standard. Where it was damaged they were recovered from the algorithm and
// checked against their neighbors:
//  - table 3-1: superframes 5, 7, 10, 15, 16, 19 and 22 (each one proven by the next value following from it)
//  - annex C.4 input register: the last word 828E is 828B (the next MI of table 3-1)
//  - annex C.4 keystream: E33B, A453, BFDF (missing), B0F2, A4AA, EEE1, 4CE8, B980; every block's other words matched
//  - annex A.4 plain text, voice frame 5 octet 2: 87 (the OCR reads 07; the ciphertext 9B needs 87 under a
//    keystream octet that matched the annex)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "p25/p25.h"
#include "p25/p25_crypt.h"

static int failures;

#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

static const uint8_t KEY[32] = {
	0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF, 0x01,
	0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF, 0x01, 0x23, 0x67, 0x89, 0xAB, 0xCD, 0xEF, 0x01, 0x23, 0x45,
};
#define IV	0x1234567890ABCDEFull

static void test_mi(void)
{
	static const p25_mi_t seq[] = {
		0x6FE2802AA403828Bull, 0xFF35B1909449B835ull, 0x7EADFBE0D23ECDDFull, 0x34B67525ADEE0EC7ull,
		0x04017ED240D17BCFull, 0x4BFF2D26B42E8B31ull, 0xD9FB26E7FD9F0B40ull, 0x1F1F6114075B0B8Full,
		0x4B50734F85B62BA2ull, 0x74B8ED38F959E1D0ull, 0x19C1D2BB4655DD1Eull, 0xA9B426C82ACA53BEull,
		0x4AD9DDF5D6E1422Full, 0x994503D614B3682Eull, 0xED6B4CE869C99E95ull, 0xCED8B11D5AAF2B91ull,
		0x46625D96AC29FFADull, 0x0964DBFDCD7F52A2ull, 0xBE9A55DE4004B0D7ull, 0x0BB21DF392C00EC6ull,
		0xD9734B3B41A17916ull, 0xBB57B0CFF2FAD2DAull, 0x5013A83D4937029Aull,
	};
	p25_mi_t mi = IV;
	for (unsigned i = 0; i < sizeof seq / sizeof seq[0]; i++) {
		mi = p25_crypt_mi_next(mi);
		CHECK(mi == seq[i]);
	}
	// The air field: MI(71) first, the ninth octet reserved (ignored in, 0 out)
	uint8_t air[9] = { 0x12, 0x34, 0x56, 0x78, 0x90, 0xAB, 0xCD, 0xEF, 0x5A }, back[9];
	CHECK(p25_crypt_mi_from_air(air) == IV);
	p25_crypt_mi_to_air(IV, back);
	CHECK(memcmp(back, air, 8) == 0 && back[8] == 0);
	// All zeroes is a fixed point: why the protocol never uses it
	CHECK(p25_crypt_mi_next(0) == 0);
}

static void test_keystream(void)
{
	// Annex C.4: the input register is the MI and the next MI; its first encryption is discarded
	static const uint8_t in[16] = { 0x12, 0x34, 0x56, 0x78, 0x90, 0xAB, 0xCD, 0xEF,
					0x6F, 0xE2, 0x80, 0x2A, 0xA4, 0x03, 0x82, 0x8B };
	static const uint8_t out1[16] = { 0xA6, 0xE3, 0x2E, 0x80, 0xFE, 0x2E, 0x01, 0x77,
					  0x0E, 0x0F, 0x96, 0x11, 0x69, 0x43, 0xCE, 0x93 };
	// Output blocks 2-15, the superframe's 213 keystream octets
	static const uint8_t ks[P25_CRYPT_SF_OCTETS] = {
		0xA4, 0xA4, 0x52, 0x20, 0x65, 0x23, 0xE3, 0x3B, 0xAD, 0x35, 0x8A, 0xF5, 0x71, 0xCB, 0x02, 0x9A,
		0x93, 0xAE, 0xFF, 0x9B, 0xDB, 0x7B, 0x31, 0x7F, 0xB8, 0x5B, 0x09, 0xF5, 0x48, 0xD7, 0xCE, 0x61,
		0x93, 0x14, 0x4C, 0xE0, 0x8F, 0x62, 0xA4, 0x53, 0xAB, 0xE5, 0xE5, 0x40, 0xC1, 0x0A, 0x3E, 0x2F,
		0x54, 0xF7, 0x69, 0x2D, 0x70, 0x7E, 0xBF, 0xDF, 0xE3, 0x1C, 0xCF, 0x53, 0x50, 0x9C, 0x89, 0x0C,
		0x30, 0xC3, 0x3C, 0x9D, 0xD5, 0xD2, 0x67, 0x1C, 0x98, 0xB5, 0x71, 0x38, 0xBF, 0x05, 0xAE, 0x2F,
		0x22, 0x50, 0xD4, 0x71, 0xB0, 0xF2, 0xC3, 0x37, 0x87, 0x3B, 0xE6, 0xDB, 0x55, 0xA5, 0x12, 0xF3,
		0x59, 0xC9, 0xA8, 0x51, 0x72, 0x17, 0x3E, 0xAF, 0x10, 0x2F, 0x8A, 0xA4, 0x48, 0xC5, 0xD8, 0x99,
		0xB1, 0x51, 0x1B, 0xB4, 0xE7, 0x12, 0x28, 0x41, 0x07, 0x44, 0xA3, 0x89, 0xDA, 0x84, 0x52, 0x32,
		0xD1, 0x07, 0x71, 0x33, 0x31, 0x20, 0x75, 0x77, 0x84, 0x8F, 0x26, 0x26, 0xA4, 0xAA, 0x39, 0x6A,
		0x6F, 0xB9, 0xAF, 0x20, 0x90, 0xCF, 0x19, 0x7C, 0xEE, 0xE1, 0x85, 0x70, 0xD3, 0x81, 0x08, 0x95,
		0x75, 0xF6, 0xFA, 0x21, 0xAA, 0x62, 0x47, 0x80, 0x25, 0xFE, 0xCE, 0xDA, 0x2A, 0x8C, 0x8F, 0x72,
		0xF3, 0x60, 0x2C, 0x95, 0xE8, 0xA6, 0xBC, 0x8B, 0x45, 0x09, 0x69, 0x57, 0x4C, 0xE8, 0xF7, 0xB5,
		0x32, 0x1E, 0x62, 0xFA, 0xB9, 0x80, 0x35, 0x5B, 0xFA, 0x5E, 0xF3, 0x96, 0xBC, 0xC0, 0x7E, 0x65,
		0xB9, 0x35, 0x86, 0x01, 0x7F,
	};
	p25_crypt_t c;
	uint8_t o[16];
	CHECK(p25_crypt_init(&c, P25_ALGID_AES256, KEY, sizeof KEY));
	aes256Encrypt(&c.aes, in, o);
	CHECK(memcmp(o, out1, sizeof o) == 0);
	CHECK(!c.ready);
	p25_crypt_superframe(&c, IV);
	CHECK(c.ready && memcmp(c.ks, ks, sizeof ks) == 0);

	// Keys and algorithms
	CHECK(p25_crypt_supported(P25_ALGID_AES256) && !p25_crypt_supported(0x81) && !p25_crypt_supported(0x80));
	CHECK(p25_crypt_key_len(P25_ALGID_AES256) == 32 && p25_crypt_key_len(0xAA) == 0);
	CHECK(!p25_crypt_init(&c, P25_ALGID_AES256, KEY, 16) && !c.ready);
	CHECK(!p25_crypt_init(&c, 0x81, KEY, 8));
	p25_crypt_clear(&c);
	CHECK(!c.ready && c.alg == 0);
}

// Annex A.4's plain text for LDU1 (the example common to every annex), and annex C.4's cipher text of it
static const uint8_t LC_PLAIN[8] = { 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x01 };
static const uint8_t PLAIN[9][11] = {
	{ 0x0C, 0xEE, 0x42, 0x22, 0x6F, 0x61, 0x01, 0xAB, 0x31, 0xEF, 0x14 },
	{ 0x0C, 0xEF, 0x40, 0x00, 0x78, 0xA7, 0x01, 0xA8, 0xFD, 0xA9, 0xAD },
	{ 0x10, 0xEF, 0x40, 0x20, 0xE8, 0xA5, 0x01, 0xAC, 0x55, 0x16, 0xEC },
	{ 0x18, 0xF6, 0x82, 0x12, 0xA8, 0x46, 0x01, 0xBC, 0xF7, 0x2A, 0x1F },
	{ 0x80, 0xDD, 0x87, 0xB1, 0x8C, 0x80, 0x00, 0x02, 0x09, 0x7B, 0xBA },
	{ 0x34, 0xF0, 0xAC, 0x16, 0xF0, 0x4C, 0x00, 0xB3, 0xBE, 0x61, 0xE5 },
	{ 0x34, 0xE9, 0x74, 0x60, 0xB7, 0x03, 0x00, 0x22, 0xF0, 0x69, 0x3A },
	{ 0x30, 0xDE, 0x25, 0xC4, 0x08, 0x61, 0x00, 0x67, 0xAE, 0x87, 0x0B },
	{ 0x3C, 0xD2, 0x86, 0xDE, 0x30, 0xA4, 0x00, 0x08, 0xD7, 0xA2, 0xB4 },
};
static const uint8_t CIPHER[9][11] = {
	{ 0xF9, 0x9F, 0x89, 0x20, 0xF5, 0xF2, 0xAF, 0x54, 0xAA, 0x34, 0x6F },
	{ 0x3D, 0x90, 0xF8, 0x5B, 0x71, 0x52, 0x49, 0x7F, 0x33, 0xC8, 0x3E },
	{ 0x04, 0xA3, 0xA0, 0xAF, 0x8A, 0x01, 0x52, 0x07, 0xB0, 0xF3, 0xAC },
	{ 0xD9, 0xFC, 0xBC, 0x3D, 0xFC, 0xB1, 0x68, 0x91, 0x87, 0x54, 0xA0 },
	{ 0x5F, 0x3E, 0x9B, 0x7E, 0xDF, 0xD0, 0x9C, 0x8B, 0x05, 0x4B, 0x79 },
	{ 0x08, 0x6D, 0x79, 0xC4, 0x97, 0x50, 0x98, 0x06, 0xCF, 0x59, 0x5A },
	{ 0x31, 0x47, 0x5B, 0x42, 0xE7, 0xD7, 0x71, 0x92, 0x02, 0xAA, 0x0D },
	{ 0xB7, 0xE5, 0xC3, 0x1F, 0x5D, 0xC4, 0x12, 0x94, 0xF7, 0x4E, 0xA3 },
	{ 0x2B, 0xEC, 0x29, 0xCE, 0x1F, 0x2E, 0xA4, 0x40, 0x12, 0x7A, 0x2D },
};

static void test_example_ldu1(void)
{
	p25_crypt_t c;
	CHECK(p25_crypt_init(&c, P25_ALGID_AES256, KEY, sizeof KEY));
	p25_crypt_superframe(&c, IV);
	uint8_t f[11];
	for (uint8_t n = 0; n < 9; n++) {
		memcpy(f, PLAIN[n], sizeof f);
		p25_crypt_voice(&c, n, f);
		CHECK(memcmp(f, CIPHER[n], sizeof f) == 0);
		p25_crypt_voice(&c, n, f);
		CHECK(memcmp(f, PLAIN[n], sizeof f) == 0);
	}
	// The low speed data after frame 8: 00 00 in, 51 72 out
	uint8_t lsd[2] = { 0, 0 };
	p25_crypt_lsd(&c, 0, lsd);
	CHECK(lsd[0] == 0x51 && lsd[1] == 0x72);
	// The example's LC goes out as it came in: its format octet's P flag is clear
	uint8_t lc[P25_LC_BYTES] = { 0x00 };
	memcpy(&lc[1], LC_PLAIN, 8);
	p25_crypt_lc(&c, lc);
	CHECK(lc[0] == 0x00 && memcmp(&lc[1], LC_PLAIN, 8) == 0);
}

// Every keystream octet goes to exactly one place, except the 3 reserved ones at the start
static void test_accounting(void)
{
	p25_crypt_t c;
	memset(&c, 0, sizeof c);
	c.ready = true;
	for (unsigned at = 0; at < P25_CRYPT_SF_OCTETS; at++) {
		memset(c.ks, 0, sizeof c.ks);
		c.ks[at] = 0x01;
		unsigned hits = 0;
		for (uint8_t n = 0; n < 18; n++) {
			uint8_t f[P25_IMBE_BYTES] = { 0 };
			p25_crypt_voice(&c, n, f);
			for (unsigned i = 0; i < sizeof f; i++) {
				hits += f[i];
			}
		}
		uint8_t lc[P25_LC_BYTES] = { 0x80 };	// protected
		p25_crypt_lc(&c, lc);
		for (unsigned i = 1; i < sizeof lc; i++) {
			hits += lc[i];
		}
		CHECK(lc[0] == 0x80);
		for (uint8_t n = 0; n < 2; n++) {
			uint8_t lsd[2] = { 0, 0 };
			p25_crypt_lsd(&c, n, lsd);
			hits += (unsigned)lsd[0] + lsd[1];
		}
		CHECK(hits == (at < 3 ? 0u : 1u));
	}
	// Each part at the octet the standard numbers it (# - 1): LC 4, frame 1 12, LSD 100 and 201, frame 9 102,
	// frame 10 113 (LDU2's first), frame 18 203
	struct { int frame; unsigned at; } where[] = { { 0, 11 }, { 8, 101 }, { 9, 112 }, { 17, 202 } };
	for (unsigned w = 0; w < sizeof where / sizeof where[0]; w++) {
		memset(c.ks, 0, sizeof c.ks);
		c.ks[where[w].at] = 0xFF;
		uint8_t f[P25_IMBE_BYTES] = { 0 };
		p25_crypt_voice(&c, (uint8_t)where[w].frame, f);
		CHECK(f[0] == 0xFF);
	}
	memset(c.ks, 0, sizeof c.ks);
	c.ks[3] = 0xFF;
	c.ks[99] = 0xAA;
	c.ks[200] = 0x55;
	uint8_t lc[P25_LC_BYTES] = { 0x80 }, a[2] = { 0, 0 }, b[2] = { 0, 0 };
	p25_crypt_lc(&c, lc);
	p25_crypt_lsd(&c, 0, a);
	p25_crypt_lsd(&c, 1, b);
	CHECK(lc[1] == 0xFF && a[0] == 0xAA && b[0] == 0x55);

	// Nothing happens without a keystream, or for a frame or LSD number out of range
	c.ready = false;
	uint8_t f[P25_IMBE_BYTES] = { 0 };
	p25_crypt_voice(&c, 0, f);
	CHECK(f[0] == 0);
	c.ready = true;
	memset(c.ks, 0xFF, sizeof c.ks);
	p25_crypt_voice(&c, 18, f);
	p25_crypt_lsd(&c, 2, a);
	CHECK(f[0] == 0 && a[0] == 0xAA);
}

// Table 5-4 groups u0..u7 into w0..w10. Our frame (core/fec/imbe_frame.h) is the same words first bit first: the
// two must be the same octets, which is why a plain octet XOR is right
static void test_voice_octets(void)
{
	static const uint8_t bits[8] = { 12, 12, 12, 12, 11, 11, 11, 7 };
	srand(102);
	for (int t = 0; t < 1000; t++) {
		uint16_t u[8];
		for (int k = 0; k < 8; k++) {
			u[k] = (uint16_t)(rand() & ((1 << bits[k]) - 1));
		}
		// Table 5-4, octet by octet
		uint8_t w[11] = {
			(uint8_t)(u[0] >> 4),
			(uint8_t)((u[0] & 0x0F) << 4 | u[1] >> 8),
			(uint8_t)u[1],
			(uint8_t)(u[2] >> 4),
			(uint8_t)((u[2] & 0x0F) << 4 | u[3] >> 8),
			(uint8_t)u[3],
			(uint8_t)(u[4] >> 3),
			(uint8_t)((u[4] & 0x07) << 5 | u[5] >> 6),
			(uint8_t)((u[5] & 0x3F) << 2 | u[6] >> 9),
			(uint8_t)(u[6] >> 1),
			(uint8_t)((u[6] & 0x01) << 7 | u[7]),
		};
		// Ours: each word's bits, most significant first, one after another
		uint8_t ours[P25_IMBE_BYTES] = { 0 };
		unsigned o = 0;
		for (int k = 0; k < 8; k++) {
			for (int b = bits[k]; b--; o++) {
				ours[o >> 3] |= (uint8_t)(((u[k] >> b) & 1) << (7 - (o & 7)));
			}
		}
		CHECK(o == 88 && memcmp(w, ours, sizeof w) == 0);
	}
}

static void test_round_trip(void)
{
	// A whole superframe and the next: encrypt then decrypt gives the plain text, the next MI's keystream differs
	p25_crypt_t tx, rx;
	CHECK(p25_crypt_init(&tx, P25_ALGID_AES256, KEY, sizeof KEY));
	CHECK(p25_crypt_init(&rx, P25_ALGID_AES256, KEY, sizeof KEY));
	p25_mi_t mi = 0x0102030405060708ull;
	uint8_t first[P25_CRYPT_SF_OCTETS];
	for (int sf = 0; sf < 3; sf++, mi = p25_crypt_mi_next(mi)) {
		p25_crypt_superframe(&tx, mi);
		p25_crypt_superframe(&rx, mi);
		if (sf == 0) {
			memcpy(first, tx.ks, sizeof first);
		} else {
			CHECK(memcmp(first, tx.ks, sizeof first) != 0);
		}
		for (uint8_t n = 0; n < 18; n++) {
			uint8_t f[P25_IMBE_BYTES], g[P25_IMBE_BYTES];
			for (unsigned i = 0; i < sizeof f; i++) {
				f[i] = (uint8_t)(n * 17 + i);
			}
			memcpy(g, f, sizeof g);
			p25_crypt_voice(&tx, n, g);
			CHECK(memcmp(f, g, sizeof f) != 0);
			p25_crypt_voice(&rx, n, g);
			CHECK(memcmp(f, g, sizeof f) == 0);
		}
		uint8_t lc[P25_LC_BYTES] = { 0x80, 1, 2, 3, 4, 5, 6, 7, 8 }, l2[P25_LC_BYTES];
		memcpy(l2, lc, sizeof l2);
		p25_crypt_lc(&tx, l2);
		CHECK(l2[0] == 0x80 && memcmp(lc, l2, sizeof lc) != 0);
		p25_crypt_lc(&rx, l2);
		CHECK(memcmp(lc, l2, sizeof lc) == 0);
	}
	// A wrong key gives something else
	uint8_t other[32];
	memcpy(other, KEY, sizeof other);
	other[31] ^= 1;
	CHECK(p25_crypt_init(&rx, P25_ALGID_AES256, other, sizeof other));
	p25_crypt_superframe(&tx, IV);
	p25_crypt_superframe(&rx, IV);
	CHECK(memcmp(tx.ks, rx.ks, sizeof tx.ks) != 0);
}

int main(void)
{
	test_mi();
	test_keystream();
	test_example_ldu1();
	test_accounting();
	test_voice_octets();
	test_round_trip();
	if (failures) {
		printf("p25CryptTest: %d failures\n", failures);
		return 1;
	}
	printf("p25CryptTest: all passed\n");
	return 0;
}
