// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Capacity Plus PDUs (core/dmr/trunk/cp_pdu): every vector of docs/spec/capacity-plus.md 7.1-7.7 through the
// standard checks (CSBK CRC-CCITT mask 0xA5A5, short LC CRC-8, voice LC RS(12,9)) and the parsers, then the
// reassembly rules of 3.2.3.
//
//   make -C tests/host cpPduTest && (cd tests/host && ./cpPduTest)
#include <stdio.h>
#include <string.h>
#include "dmr/trunk/cp_pdu.h"
#include "dmr/call/dmr_lc.h"
#include "dmr/fec/dmrCach.h"

static int failures;
static int checks;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } while (0)

// "BE 10 C1 ..." to octets: returns the count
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

static bool csbk_crc_ok(const uint8_t d[CP_CSBK_BYTES])
{
	uint16_t crc = dmr_crc_ccitt(d, 10) ^ DMR_CRC_MASK_CSBK;
	return d[10] == (uint8_t)(crc >> 8) && d[11] == (uint8_t)crc;
}

typedef struct {
	const char *id;
	const char *hex;
} vec_t;

// Every CSBK section 7 marks CRC good (28)
static const vec_t good[] = {
	{ "V1", "BE 10 C1 00 00 00 00 00 00 00 35 7D" },
	{ "V2", "BE 10 E1 00 00 00 00 00 00 00 4E 15" },
	{ "V3", "BE 10 C2 80 01 00 00 00 00 00 13 51" },
	{ "V4", "BE 10 E2 80 01 00 00 00 00 00 68 39" },
	{ "V5", "BE 10 E1 40 03 00 00 00 00 00 5D 19" },
	{ "V6", "BE 10 C1 40 03 00 00 00 00 00 26 71" },
	{ "V7", "BE 10 E2 80 03 00 00 00 00 00 E3 79" },
	{ "V8", "BE 10 EA 80 66 80 6A 00 00 00 F2 13" },
	{ "V9", "BE 10 C1 00 00 80 40 02 8D 00 7A 95" },
	{ "V10", "BE 10 E4 00 00 80 20 52 09 00 99 03" },
	{ "V11", "BE 10 E2 00 00 80 80 30 39 00 03 20" },
	{ "V12", "BE 10 C2 00 00 90 80 30 39 00 7C 12" },
	{ "V13", "BE 10 C2 00 00 80 80 30 39 00 78 48" },
	{ "V14", "BE 10 E4 20 14 00 00 00 00 00 74 78" },
	{ "V15a", "BE 10 85 80 3C 00 80 10 00 01 CD 2C" },
	{ "V15b", "BE 10 45 00 00 00 00 00 00 00 C7 91" },
	{ "V16a", "BE 10 A5 80 3C 00 80 10 00 01 B6 44" },
	{ "V16b", "BE 10 65 00 00 00 00 00 00 00 BC F9" },
	{ "V17a", "BE 10 A4 80 3C 00 80 60 00 01 29 9F" },
	{ "V17b", "BE 10 44 01 DD 00 00 00 00 00 D2 D4" },
	{ "V18", "BE 10 A6 88 09 17 00 80 40 01 4A 52" },
	{ "V19", "BB 10 E1 0A 21 31 00 00 00 00 A9 3C" },
	{ "V20", "BB 10 C1 0A 21 31 00 00 00 00 D2 54" },
	{ "V21", "BB 10 E2 12 11 31 00 00 00 00 EA 13" },
	{ "V22", "BB 10 C2 1A 11 21 00 00 00 00 06 8C" },
	{ "V23", "BB 10 E2 9A 11 21 00 00 00 00 D6 1D" },
	{ "V24", "BA 10 C1 3B 61 11 51 00 00 00 3D D6" },
	{ "V25", "BA 10 E1 3B 61 11 51 00 00 00 46 BE" },
};

static const uint8_t *vec(const char *id)
{
	static uint8_t d[CP_CSBK_BYTES];
	for (unsigned i = 0; i < sizeof(good) / sizeof(good[0]); i++) {
		if (strcmp(good[i].id, id) == 0) {
			hex(good[i].hex, d, sizeof(d));
			return d;
		}
	}
	printf("no vector %s\n", id);
	return NULL;
}

static void test_crc(void)
{
	uint8_t d[CP_CSBK_BYTES];
	for (unsigned i = 0; i < sizeof(good) / sizeof(good[0]); i++) {
		CHECK(hex(good[i].hex, d, sizeof(d)) == CP_CSBK_BYTES, "%s: length", good[i].id);
		CHECK(csbk_crc_ok(d), "%s: CRC fails", good[i].id);
	}
	CHECK(sizeof(good) / sizeof(good[0]) == 28, "28 good CSBKs");
	// V32 (restricted access): fails the standard check
	hex("BD 10 80 02 00 02 8D 01 00 01 E6 41", d, sizeof(d));
	CHECK(!csbk_crc_ok(d), "V32: CRC passes");
}

// --- System Status, single CSBK (7.1) ---

static void only(const char *id, cp_status_t *s)
{
	cp_reasm_t r;
	cp_reasm_reset(&r);
	bool partial = true;
	CHECK(cp_reasm_feed(&r, vec(id), s, &partial), "%s: not whole", id);
	CHECK(!partial, "%s: partial", id);
	CHECK(s->complete, "%s: not complete", id);
}

static void test_status_single(void)
{
	cp_status_t s;
	cp_csbk_hdr_t h;

	CHECK(cp_csbk_hdr(vec("V1"), &h), "V1 hdr");
	CHECK(h.op == CP_OP_STATUS && h.frag == CP_FRAG_ONLY && h.slot == 1 && h.rest_lsn == 1, "V1 hdr fields");
	CHECK(cp_csbk_hdr(vec("V2"), &h) && h.slot == 2 && h.rest_lsn == 1, "V2 hdr");
	only("V1", &s);
	CHECK(s.rest_lsn == 1 && s.group_map == 0 && s.indiv_map == 0, "V1");
	only("V2", &s);
	CHECK(s.rest_lsn == 1 && s.group_map == 0 && s.indiv_map == 0, "V2");

	const char *v34[] = { "V3", "V4" };
	for (unsigned i = 0; i < 2; i++) {
		only(v34[i], &s);
		CHECK(s.rest_lsn == 2 && s.group_map == 0x0001 && s.tg[0] == 1 && s.indiv_map == 0, "%s", v34[i]);
	}
	const char *v56[] = { "V5", "V6" };
	for (unsigned i = 0; i < 2; i++) {
		only(v56[i], &s);
		CHECK(s.rest_lsn == 1 && s.group_map == 0x0002 && s.tg[1] == 3, "%s", v56[i]);
	}
	CHECK(cp_csbk_hdr(vec("V5"), &h) && h.slot == 2, "V5 slot 2");
	CHECK(cp_csbk_hdr(vec("V6"), &h) && h.slot == 1, "V6 slot 1");
	only("V7", &s);
	CHECK(s.rest_lsn == 2 && s.group_map == 0x0001 && s.tg[0] == 3, "V7");
	only("V8", &s);
	CHECK(s.rest_lsn == 10 && s.group_map == ((1u << 0) | (1u << 8)) && s.tg[0] == 102 && s.tg[8] == 106, "V8");
	only("V9", &s);
	CHECK(s.rest_lsn == 1 && s.group_map == 0 && s.indiv_map == 0x0002 && s.indiv_id[1] == 653, "V9");
	only("V10", &s);
	CHECK(s.rest_lsn == 4 && s.indiv_map == 0x0004 && s.indiv_id[2] == 21001, "V10");
	const char *v11[] = { "V11", "V12", "V13" };
	for (unsigned i = 0; i < 3; i++) {
		only(v11[i], &s);
		CHECK(s.rest_lsn == 2 && s.indiv_map == 0x0001 && s.indiv_id[0] == 12345 && s.group_map == 0, "%s",
		      v11[i]);
	}
	CHECK(cp_csbk_hdr(vec("V12"), &h) && h.slot == 1, "V12 slot 1");
	only("V14", &s);
	CHECK(s.rest_lsn == 4 && s.group_map == 0x0004 && s.tg[2] == 20, "V14");
}

// --- Fragments (7.2, 3.2.3) ---

static void test_fragments(void)
{
	cp_reasm_t r;
	cp_status_t s;
	bool partial;
	cp_reasm_reset(&r);

	// V15a, V16a, V15b, V16b: two complete statuses, one per slot
	CHECK(!cp_reasm_feed(&r, vec("V15a"), &s, &partial) && partial && s.rest_lsn == 5, "V15a");
	CHECK(s.group_map == 1 && s.tg[0] == 60 && s.indiv_map == 0x0008 && s.indiv_id[3] == 1 && !s.complete,
	      "V15a partial entries");
	CHECK(!cp_reasm_feed(&r, vec("V16a"), &s, &partial) && partial && s.rest_lsn == 5, "V16a");
	int whole = 0;
	const char *last[] = { "V15b", "V16b" };
	for (unsigned i = 0; i < 2; i++) {
		if (cp_reasm_feed(&r, vec(last[i]), &s, &partial)) {
			whole++;
			CHECK(s.complete && s.rest_lsn == 5 && s.group_map == 1 && s.tg[0] == 60 && s.indiv_map == 0x0008 &&
			      s.indiv_id[3] == 1, "%s: status", last[i]);
		}
	}
	CHECK(whole == 2, "V15/V16: %d whole", whole);
	CHECK(r.dropped == 0, "V15/V16 dropped %u", (unsigned)r.dropped);

	// V17 payload
	uint8_t p[14];
	hex("80 3C 00 80 60 00 01 01 DD 00 00 00 00 00", p, sizeof(p));
	cp_status_parse(p, sizeof(p), 4, true, &s);
	CHECK(s.complete && s.group_map == 1 && s.tg[0] == 60 && s.indiv_map == 0x0006 && s.indiv_id[1] == 1 &&
	      s.indiv_id[2] == 477, "V17 payload");

	// V17a + V17b come from different slots: not joined, the Rest Channel taken from each
	cp_reasm_reset(&r);
	CHECK(!cp_reasm_feed(&r, vec("V17a"), &s, &partial) && partial && s.rest_lsn == 4, "V17a");
	CHECK(!cp_reasm_feed(&r, vec("V17b"), &s, &partial) && partial && s.rest_lsn == 4, "V17b joined");
	CHECK(r.dropped == 1, "V17b: orphan counted");

	// V18: the first fragment only. LSN 2's ID is cut: not reported, the entries before it are
	cp_reasm_reset(&r);
	CHECK(!cp_reasm_feed(&r, vec("V18"), &s, &partial) && partial, "V18");
	CHECK(s.rest_lsn == 6 && s.group_map == ((1u << 0) | (1u << 4)) && s.tg[0] == 9 && s.tg[4] == 23, "V18 groups");
	CHECK(s.indiv_map == 0 && s.indiv_id[1] == 0 && !s.complete, "V18: an ID guessed");
	// Its last fragment completes it: radio 1 x 256 + 0xDD = 477
	uint8_t l[CP_CSBK_BYTES] = { 0xBE, 0x10, 0x66, 0xDD, 0, 0, 0, 0, 0, 0 };
	dmr_crc16_append(l, DMR_CRC_MASK_CSBK);
	CHECK(cp_reasm_feed(&r, l, &s, &partial) && s.indiv_map == 0x0002 && s.indiv_id[1] == 477 && s.complete,
	      "V18 + last");

	// A middle or last fragment with no first is dropped; a middle one joins
	cp_reasm_reset(&r);
	uint8_t mid[CP_CSBK_BYTES] = { 0xBE, 0x10, 0x05 };
	dmr_crc16_append(mid, DMR_CRC_MASK_CSBK);
	CHECK(!cp_reasm_feed(&r, mid, &s, &partial) && r.dropped == 1, "orphan middle");
	cp_reasm_feed(&r, vec("V15a"), &s, &partial);
	CHECK(!cp_reasm_feed(&r, mid, &s, &partial) && partial && r.dropped == 1, "middle");
	CHECK(r.s[0].n == 2 && r.s[0].len == 14, "middle taken");
	CHECK(cp_reasm_feed(&r, vec("V15b"), &s, &partial) && s.indiv_id[3] == 1, "first, middle, last");

	// A first fragment drops an open sequence on its slot; an only one too
	cp_reasm_reset(&r);
	cp_reasm_feed(&r, vec("V15a"), &s, &partial);
	cp_reasm_feed(&r, vec("V15a"), &s, &partial);
	CHECK(r.dropped == 1, "first over first");
	CHECK(cp_reasm_feed(&r, vec("V1"), &s, &partial) && r.dropped == 2, "only over first");

	// A bad CRC on the slot drops its sequence, not the other slot's
	cp_reasm_reset(&r);
	cp_reasm_feed(&r, vec("V15a"), &s, &partial);
	cp_reasm_feed(&r, vec("V16a"), &s, &partial);
	cp_reasm_bad(&r, 1);
	CHECK(!cp_reasm_feed(&r, vec("V15b"), &s, &partial), "slot 1 kept after a bad CRC");
	CHECK(cp_reasm_feed(&r, vec("V16b"), &s, &partial), "slot 2 lost by slot 1's bad CRC");
	cp_reasm_feed(&r, vec("V15a"), &s, &partial);
	cp_reasm_bad(&r, 0);
	CHECK(!r.s[0].open && !r.s[1].open, "bad CRC, slot unknown: both dropped");

	// At most 7 fragments: first, 5 middle, last
	cp_reasm_reset(&r);
	cp_reasm_feed(&r, vec("V15a"), &s, &partial);
	for (int i = 0; i < 5; i++) {
		cp_reasm_feed(&r, mid, &s, &partial);
	}
	CHECK(r.s[0].open && r.s[0].n == 6 && r.dropped == 0, "5 middles");
	cp_reasm_feed(&r, mid, &s, &partial);
	CHECK(!r.s[0].open && r.dropped == 1, "a 6th middle drops the sequence");

	// A later fragment naming another Rest Channel belongs to another status
	cp_reasm_reset(&r);
	cp_reasm_feed(&r, vec("V15a"), &s, &partial);
	uint8_t other[CP_CSBK_BYTES] = { 0xBE, 0x10, 0x46 };
	dmr_crc16_append(other, DMR_CRC_MASK_CSBK);
	CHECK(!cp_reasm_feed(&r, other, &s, &partial) && s.rest_lsn == 6 && r.dropped == 1, "Rest Channel changed");

	// Not a status
	CHECK(!cp_reasm_feed(&r, vec("V19"), &s, &partial) && !partial, "neighbor CSBK fed");
}

static void test_status_rules(void)
{
	cp_status_t s;
	// Any nonzero flag: an individual section follows (0x90 in V12, here 0x01)
	uint8_t a[] = { 0x00, 0x00, 0x01, 0x80, 0x30, 0x39, 0x00 };
	cp_status_parse(a, sizeof(a), 2, true, &s);
	CHECK(s.indiv_map == 1 && s.indiv_id[0] == 12345, "flag 0x01");
	// The LSN 9-16 individual bitmap, read when nonzero (3.2.2 "U" row)
	uint8_t b[] = { 0x00, 0x00, 0x80, 0x00, 0x40, 0x12, 0x34, 0x00 };
	cp_status_parse(b, sizeof(b), 1, true, &s);
	CHECK(s.indiv_map == (1u << 9) && s.indiv_id[9] == 0x1234 && s.complete, "LSN 10 individual");
	// ... and absent at the end of a whole payload: still complete
	uint8_t c[] = { 0x00, 0x00, 0x80, 0x80, 0x00, 0x05 };
	cp_status_parse(c, sizeof(c), 1, true, &s);
	CHECK(s.indiv_map == 1 && s.indiv_id[0] == 5 && s.complete, "no 9-16 octet");
	// Cut inside the LSN 9-16 group IDs
	uint8_t d[] = { 0x80, 0x07, 0xC0, 0x08 };
	cp_status_parse(d, sizeof(d), 1, true, &s);
	CHECK(s.group_map == ((1u << 0) | (1u << 8)) && s.tg[8] == 8 && !s.complete, "cut in group IDs");
}

// --- LSN numbering (1.2) ---

static void test_lsn(void)
{
	CHECK(cp_lsn_rpt(1) == 1 && cp_lsn_slot(1) == 1, "LSN 1");
	CHECK(cp_lsn_rpt(2) == 1 && cp_lsn_slot(2) == 2, "LSN 2");
	CHECK(cp_lsn_rpt(9) == 5 && cp_lsn_slot(9) == 1, "LSN 9");
	CHECK(cp_lsn_rpt(16) == 8 && cp_lsn_slot(16) == 2, "LSN 16");
	CHECK(cp_lsn_rpt(0) == 0, "LSN 0");
	CHECK(cp_lsn(5, 1) == 9 && cp_lsn(1, 2) == 2, "cp_lsn");
}

// --- Neighbor CSBK (7.3) ---

static void test_neighbor(void)
{
	cp_neighbor_t n;
	CHECK(cp_neighbor_parse(vec("V19"), &n), "V19");
	CHECK(n.rest_lsn == 1 && n.site == 1 && n.n == 2 && !n.flag, "V19 fields");
	CHECK(n.nbr[0].site == 2 && n.nbr[0].rest_lsn == 1 && n.nbr[1].site == 3 && n.nbr[1].rest_lsn == 1, "V19 nbrs");
	CHECK(cp_neighbor_parse(vec("V20"), &n) && n.site == 1 && n.n == 2 && n.nbr[1].site == 3, "V20");
	cp_csbk_hdr_t h;
	CHECK(cp_csbk_hdr(vec("V20"), &h) && h.slot == 1 && h.frag == CP_FRAG_ONLY && h.op == CP_OP_NEIGHBOR, "V20 hdr");
	CHECK(cp_neighbor_parse(vec("V21"), &n), "V21");
	CHECK(n.rest_lsn == 2 && n.site == 2 && n.n == 2 && n.nbr[0].site == 1 && n.nbr[0].rest_lsn == 1 &&
	      n.nbr[1].site == 3 && n.nbr[1].rest_lsn == 1, "V21 fields");
	CHECK(cp_neighbor_parse(vec("V22"), &n), "V22");
	CHECK(n.rest_lsn == 2 && n.site == 3 && n.n == 2 && n.nbr[0].site == 1 && n.nbr[1].site == 2 && !n.flag,
	      "V22 fields");
	CHECK(cp_neighbor_parse(vec("V23"), &n) && n.site == 3 && n.n == 2 && n.flag, "V23");
	CHECK(!cp_neighbor_parse(vec("V1"), &n), "status as neighbor");
	// A count of 7 reads as 6
	uint8_t d[CP_CSBK_BYTES] = { 0xBB, 0x10, 0xC1, 0x0F, 0x21, 0x31, 0x41, 0x51, 0x61, 0x71 };
	CHECK(cp_neighbor_parse(d, &n) && n.n == 6 && n.nbr[5].site == 7, "count 7");
}

static void test_unknown_3a(void)
{
	cp_csbk_hdr_t h;
	CHECK(cp_csbk_hdr(vec("V24"), &h) && h.op == CP_OP_UNKNOWN_3A && h.slot == 1 && h.rest_lsn == 1, "V24");
	CHECK(cp_csbk_hdr(vec("V25"), &h) && h.op == CP_OP_UNKNOWN_3A && h.slot == 2 && h.rest_lsn == 1, "V25");
	uint8_t d[CP_CSBK_BYTES] = { 0x99, 0x00 };
	CHECK(!cp_csbk_hdr(d, &h), "FID 0 taken");
}

// --- Rest channel short LC (7.5) ---

static void test_slc(void)
{
	uint32_t v26 = 0xF100408u, v27 = 0xF100508u, v26x = 0xF100400u;
	CHECK(dmrShortLcCrc8(v26) == 0x1C, "V26 CRC");
	CHECK(dmrShortLcCrc8(v27) == 0x09, "V27 CRC");
	CHECK(dmrShortLcCrc8(v26x) != 0x1C, "V26x CRC passes");
	uint8_t lsn, site;
	CHECK(cp_slc_parse(v26, &lsn, &site) && lsn == 4 && site == 1, "V26");
	CHECK(cp_slc_parse(v27, &lsn, &site) && lsn == 5 && site == 1, "V27");
	CHECK(!cp_slc_parse(0xE100408u, &lsn, &site), "SLCO 14 taken");
	CHECK(!cp_slc_parse(0xF110408u, &lsn, &site), "d0 0x11 taken");
	CHECK(cp_slc_parse(0xF101008u, &lsn, &site) && lsn == 16, "LSN 16 (bit 4)");
}

// --- Voice LCs (7.6) ---

static void test_lc(void)
{
	uint8_t full[DMR_LC_FULL_BYTES], lc[DMR_LC_BYTES];
	cp_lc_t l;

	hex("07 10 00 00 52 09 04 52 0A 50 ED 7F", full, sizeof(full));
	CHECK(dmr_lc_decode_full(full, 0x96, lc) == 0, "V28 RS");
	CHECK(cp_lc_parse(lc, &l), "V28");
	CHECK(!l.group && l.dst == 21001 && l.src == 21002 && l.rest_lsn == 4 && !l.emergency && !l.privacy &&
	      l.flco == CP_FLCO_PRIVATE_SETUP, "V28 fields");

	hex("04 10 00 00 00 66 0A 00 00 70 35 97", full, sizeof(full));
	CHECK(dmr_lc_decode_full(full, 0x96, lc) != 0, "V29 RS passes");
	CHECK(cp_lc_parse(full, &l), "V29");
	CHECK(l.group && l.dst == 102 && l.rest_lsn == 10 && l.src == 0 && l.flco == CP_FLCO_GROUP_SETUP, "V29 fields");

	hex("00 10 60 00 00 14 00 42 AB 23 8A 2A", full, sizeof(full));
	CHECK(dmr_lc_decode_full(full, 0x99, lc) != 0, "V30 RS passes");
	CHECK(cp_lc_parse(full, &l), "V30");
	CHECK(l.group && l.dst == 20 && l.src == 17067 && l.privacy && !l.emergency && l.rest_lsn == 0, "V30 fields");

	hex("20 10 60 00 00 14 00 42 AB", lc, sizeof(lc));
	CHECK(cp_lc_parse(lc, &l), "V31");
	CHECK(l.group && l.dst == 20 && l.src == 17067 && l.flco == 0x20, "V31 fields");

	// FID 0 standard group and private, FLCO 0x23
	uint8_t g[9] = { 0x00, 0x00, 0x80, 0x00, 0x00, 0x05, 0x00, 0x01, 0x02 };
	CHECK(cp_lc_parse(g, &l) && l.group && l.dst == 5 && l.src == 0x102 && l.emergency, "FID 0 group");
	uint8_t p[9] = { 0x03, 0x00, 0x00, 0x00, 0x30, 0x39, 0x00, 0x00, 0x07 };
	CHECK(cp_lc_parse(p, &l) && !l.group && l.dst == 12345 && l.src == 7, "FID 0 private");
	p[0] = 0x23;
	p[1] = 0x10;
	CHECK(cp_lc_parse(p, &l) && !l.group && l.dst == 12345, "FLCO 0x23");
	// Not Cap+: FID 0 FLCO 0x04, another FID, protected
	p[0] = 0x04;
	p[1] = 0x00;
	CHECK(!cp_lc_parse(p, &l), "FID 0 FLCO 4 taken");
	p[0] = 0x00;
	p[1] = 0x06;
	CHECK(!cp_lc_parse(p, &l), "FID 6 taken");
	p[0] = 0x80;
	p[1] = 0x10;
	CHECK(!cp_lc_parse(p, &l), "protected LC taken");
}

// --- Preamble CSBK (7.7) ---

static void test_preamble(void)
{
	uint8_t d[CP_CSBK_BYTES];
	cp_preamble_t p;
	hex("BD 10 80 02 00 02 8D 01 00 01 E6 41", d, sizeof(d));
	CHECK(cp_preamble_parse(d, &p), "V32");
	CHECK(p.data && !p.group && p.blocks == 2 && p.dst == 653 && p.rest_lsn == 1 && p.src == 1, "V32 fields");
	CHECK(!cp_preamble_parse(vec("V1"), &p), "status as preamble");
}

int main(void)
{
	test_crc();
	test_lsn();
	test_status_single();
	test_fragments();
	test_status_rules();
	test_neighbor();
	test_unknown_3a();
	test_slc();
	test_lc();
	test_preamble();
	printf("cpPduTest: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
