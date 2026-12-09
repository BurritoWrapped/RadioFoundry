// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Connect Plus PDUs (core/dmr/trunk/cnp_pdu): every vector of docs/spec/connect-plus.md 8.1 and 8.2 through the
// standard checks (CSBK CRC-CCITT mask 0xA5A5, short LC CRC-8) and the parsers; the bad CRC vectors fail.
//
//   make -C tests/host cnpPduTest && (cd tests/host && ./cnpPduTest)
#include <stdio.h>
#include <string.h>
#include "dmr/trunk/cnp_pdu.h"
#include "dmr/call/dmr_lc.h"
#include "dmr/fec/dmrCach.h"

static int failures;
static int checks;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } while (0)

// "83 06 02 ..." to octets: returns the count
static unsigned hex(const char *s, uint8_t *out, unsigned max)
{
	unsigned n = 0;
	unsigned v;
	int used;
	while (n < max && sscanf(s, " %2x%n", &v, &used) == 1) {
		out[n++] = (uint8_t)v;
		s += used;
	}
	return n;
}

static bool csbk_crc_ok(const uint8_t d[CNP_CSBK_BYTES])
{
	uint16_t crc = dmr_crc_ccitt(d, 10) ^ DMR_CRC_MASK_CSBK;
	return d[10] == (uint8_t)(crc >> 8) && d[11] == (uint8_t)crc;
}

static void csbk(const char *s, uint8_t d[CNP_CSBK_BYTES])
{
	CHECK(hex(s, d, CNP_CSBK_BYTES) == CNP_CSBK_BYTES, "%s: 12 octets", s);
}

// --- 8.1: CSBKs ---

static void test_crc(void)
{
	static const char *const good[] = {
		"83 06 02 4D E7 01 D0 77 10 03 C2 CA",	// V1
		"83 06 01 B9 DA 00 04 C0 28 02 AA FF",	// V2
		"81 06 01 07 2B 39 1F 00 00 08 C9 4D",	// V3
		"83 06 00 00 64 00 00 0A 30 02 EE 86",	// V4
		"83 06 00 00 65 00 00 03 F8 03 BA 6B",	// V5
		"86 06 00 00 65 18 00 00 00 00 8D 37",	// V6
		"8C 06 00 00 65 00 00 00 00 00 1F 81",	// V7
	};
	uint8_t d[CNP_CSBK_BYTES];
	for (unsigned i = 0; i < sizeof good / sizeof good[0]; i++) {
		csbk(good[i], d);
		CHECK(csbk_crc_ok(d), "V%u: CRC fails", i + 1);
	}
	csbk("83 06 02 4D E7 01 D0 77 10 03 C2 CB", d);	// V8
	CHECK(!csbk_crc_ok(d), "V8: CRC passes");
}

static void test_grants(void)
{
	uint8_t d[CNP_CSBK_BYTES], op;
	cnp_grant_t g;

	csbk("83 06 02 4D E7 01 D0 77 10 03 C2 CA", d);	// V1
	CHECK(cnp_csbk_op(d, &op) && op == CNP_OP_VOICE_GRANT, "V1 op");
	CHECK(cnp_grant_parse(d, &g), "V1 parse");
	CHECK(g.src == 151015 && g.dst == 118903 && g.lcn == 1 && g.slot == 1 && g.type == CNP_CALL_PRIVATE,
	      "V1: %u %u %u %u %u", (unsigned)g.src, (unsigned)g.dst, g.lcn, g.slot, g.type);

	csbk("83 06 01 B9 DA 00 04 C0 28 02 AA FF", d);	// V2
	CHECK(cnp_grant_parse(d, &g) && g.src == 113114 && g.dst == 1216 && g.lcn == 2 && g.slot == 2 &&
	      g.type == CNP_CALL_GROUP, "V2");

	csbk("83 06 00 00 64 00 00 0A 30 02 EE 86", d);	// V4
	CHECK(cnp_grant_parse(d, &g) && g.src == 100 && g.dst == 10 && g.lcn == 3 && g.slot == 1 &&
	      g.type == CNP_CALL_GROUP, "V4");

	csbk("83 06 00 00 65 00 00 03 F8 03 BA 6B", d);	// V5
	CHECK(cnp_grant_parse(d, &g) && g.src == 101 && g.dst == 3 && g.lcn == 15 && g.slot == 2 &&
	      g.type == CNP_CALL_PRIVATE, "V5");

	cnp_data_grant_t dg;
	csbk("86 06 00 00 65 18 00 00 00 00 8D 37", d);	// V6
	CHECK(!cnp_grant_parse(d, &g), "V6 taken as a voice grant");
	CHECK(cnp_data_grant_parse(d, &dg) && dg.target == 101 && dg.lcn == 1 && dg.slot == 2, "V6");

	uint32_t t;
	csbk("8C 06 00 00 65 00 00 00 00 00 1F 81", d);	// V7
	CHECK(cnp_csbk_op(d, &op) && op == CNP_OP_RELEASE, "V7 op");
	CHECK(cnp_release_parse(d, &t) && t == 101, "V7");
	CHECK(!cnp_data_grant_parse(d, &dg), "V7 taken as a data grant");

	// The protect flag (3.1) and another FID: not decoded
	csbk("C3 06 00 00 64 00 00 0A 30 02 00 00", d);
	CHECK(!cnp_csbk_op(d, &op) && !cnp_grant_parse(d, &g), "protected grant decoded");
	csbk("83 10 00 00 64 00 00 0A 30 02 00 00", d);
	CHECK(!cnp_csbk_op(d, &op) && !cnp_grant_parse(d, &g), "FID 0x10 decoded");
}

static void test_neighbor(void)
{
	uint8_t d[CNP_CSBK_BYTES];
	cnp_neighbor_t n;
	csbk("81 06 01 07 2B 39 1F 00 00 08 C9 4D", d);	// V3
	CHECK(cnp_neighbor_parse(d, &n) && n.n == 5, "V3 count %u", n.n);
	static const uint8_t want[] = { 1, 7, 43, 57, 31 };
	CHECK(memcmp(n.site, want, sizeof want) == 0, "V3 sites");
	// Entries end at the first 0; bits 7-6 are masked off (3.6)
	csbk("81 06 C9 00 2B 00 00 00 00 08 00 00", d);
	CHECK(cnp_neighbor_parse(d, &n) && n.n == 1 && n.site[0] == 9, "first 0 ends the list");
}

// --- 8.2: short LCs ---

static void test_slc(void)
{
	uint32_t v9 = 0xA08D090u, v10 = 0x908D090u, v11 = 0xA08D091u;
	CHECK(dmrShortLcCrc8(v9) == 0x8E, "V9 CRC %02X", dmrShortLcCrc8(v9));
	CHECK(dmrShortLcCrc8(v10) == 0xB4, "V10 CRC %02X", dmrShortLcCrc8(v10));
	CHECK(dmrShortLcCrc8(v11) != 0x8E, "V11: CRC passes");
	cnp_slc_t s;
	CHECK(cnp_slc_parse(v9, &s) && s.control && s.network == 141 && s.site == 9, "V9");
	CHECK(cnp_slc_parse(v10, &s) && !s.control && s.network == 141 && s.site == 9, "V10");
	CHECK(cnp_slc_parse(0xAFFFFF0u, &s) && s.network == 0xFFF && s.site == 0xFF, "widest");
	CHECK(!cnp_slc_parse(0xF100408u, &s), "Capacity Plus SLCO 15 taken");
	CHECK(!cnp_slc_parse(0x2000000u, &s), "SLCO 2 taken");
}

// --- 3.10: voice LCs on traffic channels ---

static void test_lc(void)
{
	cnp_lc_t l;
	const uint8_t grp[9] = { 0x00, 0x00, 0x80, 0x00, 0x04, 0xC0, 0x01, 0xB9, 0xDA };
	CHECK(cnp_lc_parse(grp, &l) && l.group && l.dst == 1216 && l.src == 113114 && l.emergency && !l.privacy, "group");
	const uint8_t prv[9] = { 0x03, 0x10, 0x40, 0x00, 0x00, 0x03, 0x00, 0x00, 0x65 };
	CHECK(cnp_lc_parse(prv, &l) && !l.group && l.dst == 3 && l.src == 101 && l.privacy, "private");
	const uint8_t other[9] = { 0x04, 0x10, 0, 0, 0, 1, 0, 0, 1 };
	CHECK(!cnp_lc_parse(other, &l), "FLCO 4 taken");
	const uint8_t fid6[9] = { 0x00, 0x06, 0, 0, 0, 1, 0, 0, 1 };
	CHECK(!cnp_lc_parse(fid6, &l), "FID 6 taken");
}

int main(void)
{
	test_crc();
	test_grants();
	test_neighbor();
	test_slc();
	test_lc();
	printf("cnpPduTest: %d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
