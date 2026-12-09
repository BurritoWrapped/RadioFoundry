// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The Capacity Plus receive engine (core/dmr/trunk/cp_ms): the sequences of docs/spec/capacity-plus.md 7.8, then
// the hunt (active and idle passes, the next LSN after a loss), following and returning, other systems, Accept
// invalid CRC and Linked Capacity Plus site selection.
//
//   make -C tests/host cpMsTest && (cd tests/host && ./cpMsTest)
#include <stdio.h>
#include <string.h>
#include "dmr/trunk/cp_ms.h"
#include "dmr/call/dmr_lc.h"
#include "dmr/fec/dmrCach.h"

static int failures;
static int checks;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } while (0)

#define CC	1

static cp_ms_t M;
static cp_cfg_t C;
static uint32_t T;
static cp_act_t last;	// the last action
static int nact;

static void poll_all(void)
{
	cp_act_t a;
	while (cp_ms_poll(&M, T, &a)) {
		CHECK(a.type == CP_ACT_TUNE, "action %d", a.type);	// tunes only: nothing that transmits
		last = a;
		nact++;
	}
}

static void adv(uint32_t ms)
{
	for (uint32_t t = 0; t < ms; t += 10) {
		T += 10;
		poll_all();
	}
}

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

static bool crc_ok(const uint8_t d[CP_CSBK_BYTES])
{
	uint16_t crc = dmr_crc_ccitt(d, 10) ^ DMR_CRC_MASK_CSBK;
	return d[10] == (uint8_t)(crc >> 8) && d[11] == (uint8_t)crc;
}

// A CSBK on the slot its octet 2 names, CRC checked as the modem would
static void csbk_cc(const uint8_t d[CP_CSBK_BYTES], uint8_t cc)
{
	cp_ms_csbk(&M, T, (uint8_t)(((d[2] >> 5) & 1u) + 1u), cc, d, crc_ok(d));
	poll_all();
}

static void csbk(const char *h)
{
	uint8_t d[CP_CSBK_BYTES];
	hex(h, d, sizeof(d));
	csbk_cc(d, CC);
}

// A one-fragment System Status: rest LSN, slot, payload octets 3-9
static void status(uint8_t slot, uint8_t rest, const uint8_t *pl, unsigned n)
{
	uint8_t d[CP_CSBK_BYTES] = { 0xBE, 0x10, (uint8_t)(0xC0u | ((slot - 1u) << 5) | rest) };
	if (n > 0) {
		memcpy(d + 3, pl, n);
	}
	dmr_crc16_append(d, DMR_CRC_MASK_CSBK);
	csbk_cc(d, CC);
}

static void idle_status(uint8_t slot, uint8_t rest)
{
	status(slot, rest, NULL, 0);
}

static void neighbor(uint8_t slot, uint8_t rest, uint8_t site, uint8_t n, const uint8_t *e)
{
	uint8_t d[CP_CSBK_BYTES] = { 0xBB, 0x10, (uint8_t)(0xC0u | ((slot - 1u) << 5) | rest),
				     (uint8_t)((site << 3) | n) };
	if (n > 0) {
		memcpy(d + 4, e, n);
	}
	dmr_crc16_append(d, DMR_CRC_MASK_CSBK);
	csbk_cc(d, CC);
}

static void slc(uint8_t rest, uint8_t site)
{
	uint32_t w = (0xFu << 24) | (0x10u << 16) | ((uint32_t)rest << 8) | (uint32_t)(site << 3);
	cp_ms_slc(&M, T, w);
	poll_all();
}

static void lc(uint8_t slot, const char *h, bool term)
{
	uint8_t d[9];
	hex(h, d, sizeof(d));
	cp_ms_lc(&M, T, slot, CC, d, term);
	poll_all();
}

static void burst(uint8_t slot, cp_burst_t k)
{
	cp_ms_burst(&M, T, slot, CC, k);
	poll_all();
}

// Cap+ with repeaters 1..n at 450.0125 MHz + 25 kHz steps
static void cfg_capplus(uint8_t n)
{
	memset(&C, 0, sizeof(C));
	for (uint8_t i = 0; i < n; i++) {
		C.chans[i] = (cp_chan_t){ .num = (uint8_t)(i + 1u), .cc = CC, .rx_hz = 450012500u + 25000u * i,
					  .tx_hz = 455012500u + 25000u * i };
	}
	C.nchans = n;
}

// LCP: sites 1-3, repeaters 1 and 2 each
static void cfg_lcp(void)
{
	memset(&C, 0, sizeof(C));
	for (uint8_t s = 0; s < 3; s++) {
		for (uint8_t r = 0; r < 2; r++) {
			C.chans[C.nchans++] = (cp_chan_t){ .site = (uint8_t)(s + 1u), .num = (uint8_t)(r + 1u), .cc = CC,
							   .rx_hz = 460000000u + 100000u * s + 25000u * r };
		}
	}
	C.opts = CP_OPT_LCP;
	C.home_site = 1;
}

static void start(void)
{
	T = 1000;
	nact = 0;
	memset(&last, 0, sizeof(last));
	cp_ms_start(&M, &C, T);
	poll_all();
}

static bool on(uint8_t rpt, uint8_t slot)
{
	return last.type == CP_ACT_TUNE && last.chan.num == rpt && last.slot == slot &&
	       M.cfg->chans[M.on_chan].num == rpt && M.on_slot == slot;
}

// Hunt start on repeater 1, then camp on Rest LSN rest with an idle status
static void camp_on(uint8_t rest)
{
	start();
	idle_status(1, rest);
	CHECK(M.state == CP_CAMPED && M.rest_lsn == rest, "camp on %u: state %d rest %u", rest, M.state, M.rest_lsn);
}

// --- 7.8 ---

static void test_camp_from_idle(void)
{
	cfg_capplus(3);
	start();
	CHECK(M.state == CP_HUNT && on(1, 0), "hunt starts on repeater 1");
	csbk("BE 10 C1 00 00 00 00 00 00 00 35 7D");	// V1
	csbk("BE 10 E1 00 00 00 00 00 00 00 4E 15");	// V2
	CHECK(M.state == CP_CAMPED && M.rest_lsn == 1 && on(1, 0) && M.confirmed, "camped on LSN 1");
	CHECK(M.st.status == 2 && M.st.csbk == 2, "statuses %u", (unsigned)M.st.status);
}

static void test_rest_moves(void)
{
	cfg_capplus(3);
	camp_on(1);
	int n = nact;
	csbk("BE 10 C2 80 01 00 00 00 00 00 13 51");	// V3
	CHECK(M.state == CP_CAMPED && M.rest_lsn == 2 && M.cfg->chans[M.on_chan].num == 1, "rest LSN 2 on repeater 1");
	CHECK(nact == n && M.st.rest_moves == 1, "a slot change needs no retune");
}

static void test_follow_on_status(void)
{
	cfg_capplus(3);
	cp_cfg_listen(&C, 3, true);
	camp_on(1);
	csbk("BE 10 E1 40 03 00 00 00 00 00 5D 19");	// V5
	CHECK(M.state == CP_FOLLOW && on(1, 2) && M.call.group && M.call.dst == 3 && M.call.lsn == 2, "V5: LSN 2");
	CHECK(M.st.followed == 1, "followed");

	camp_on(2);
	csbk("BE 10 E2 80 03 00 00 00 00 00 E3 79");	// V7
	CHECK(M.state == CP_FOLLOW && on(1, 1) && M.call.lsn == 1 && M.rest_lsn == 2, "V7: LSN 1");
}

static void test_not_of_interest(void)
{
	cfg_capplus(3);
	camp_on(1);
	csbk("BE 10 E2 80 03 00 00 00 00 00 E3 79");	// V7
	CHECK(M.state == CP_CAMPED && M.rest_lsn == 2, "V7 not listened: on Rest LSN 2");
}

static void test_lsn_9_16(void)
{
	cfg_capplus(5);
	cp_cfg_listen(&C, 106, true);
	start();
	csbk("BE 10 EA 80 66 80 6A 00 00 00 F2 13");	// V8 heard while hunting
	CHECK(M.state == CP_FOLLOW && on(5, 1) && M.call.dst == 106 && M.rest_lsn == 10, "V8: repeater 5 slot 1");
}

static void test_private(void)
{
	cfg_capplus(3);
	C.own_id = 21001;
	C.opts = CP_OPT_PRIVATE;
	start();
	csbk("BE 10 E4 20 14 00 00 00 00 00 74 78");	// V14: Rest LSN 4, talkgroup 20 not listened
	CHECK(M.state == CP_CAMPED && M.rest_lsn == 4 && on(2, 0), "camped on repeater 2");
	csbk("BE 10 E4 00 00 80 20 52 09 00 99 03");	// V10
	CHECK(M.state == CP_FOLLOW && on(2, 1) && !M.call.group && M.call.dst == 21001 && !M.call.voice,
	      "V10: repeater 2 slot 1");
	uint8_t full[DMR_LC_FULL_BYTES], l[DMR_LC_BYTES];
	hex("07 10 00 00 52 09 04 52 0A 50 ED 7F", full, sizeof(full));	// V28
	CHECK(dmr_lc_decode_full(full, 0x96, l) == 0, "V28 RS");
	cp_ms_lc(&M, T, 1, CC, l, false);
	poll_all();
	CHECK(M.state == CP_FOLLOW && M.call.voice && M.call.src == 21002 && M.rest_lsn == 4, "V28 confirms voice");
	// A data burst after the voice LC doesn't end it
	burst(1, CP_BURST_DATA);
	CHECK(M.state == CP_FOLLOW, "data after voice");
}

static void test_individual_data(void)
{
	cfg_capplus(3);
	C.own_id = 12345;
	C.opts = CP_OPT_PRIVATE;
	camp_on(1);
	csbk("BE 10 E2 00 00 80 80 30 39 00 03 20");	// V11
	CHECK(M.state == CP_FOLLOW && on(1, 1) && !M.call.group && M.call.dst == 12345, "V11: repeater 1 slot 1");
	burst(2, CP_BURST_DATA);
	CHECK(M.state == CP_FOLLOW, "data on the other slot");
	burst(1, CP_BURST_DATA);
	CHECK(M.state == CP_CAMPED && M.rest_lsn == 2 && on(1, 0) && M.st.returns == 1, "data: back to Rest LSN 2");
	// Not followed again while the status still lists it
	csbk("BE 10 E2 00 00 80 80 30 39 00 03 20");	// V11
	csbk("BE 10 C2 00 00 90 80 30 39 00 7C 12");	// V12
	CHECK(M.state == CP_CAMPED, "data call followed again");
	idle_status(2, 2);
	csbk("BE 10 C2 00 00 80 80 30 39 00 78 48");	// V13: a new call
	CHECK(M.state == CP_FOLLOW && M.call.dst == 12345, "a new call to this radio");
	// A preamble CSBK for data on the slot leaves too
	uint8_t p[CP_CSBK_BYTES] = { 0xBD, 0x10, 0x80, 0x01, 0x00, 0x30, 0x39, 0x02, 0x00, 0x01 };
	dmr_crc16_append(p, DMR_CRC_MASK_CSBK);
	cp_ms_csbk(&M, T, 1, CC, p, true);
	poll_all();
	CHECK(M.state == CP_CAMPED, "preamble: left");
}

static void test_fragments(void)
{
	cfg_capplus(3);
	C.own_id = 1;
	C.opts = CP_OPT_PRIVATE;
	camp_on(5);	// repeater 3
	uint32_t s0 = M.st.status;
	csbk("BE 10 85 80 3C 00 80 10 00 01 CD 2C");	// V15a: the first fragment already holds LSN 4's ID
	CHECK(M.state == CP_FOLLOW && on(2, 2) && M.call.dst == 1, "V15a: radio 1 on LSN 4");

	cfg_capplus(3);
	camp_on(5);
	s0 = M.st.status;
	csbk("BE 10 85 80 3C 00 80 10 00 01 CD 2C");	// V15a
	csbk("BE 10 A5 80 3C 00 80 10 00 01 B6 44");	// V16a
	csbk("BE 10 45 00 00 00 00 00 00 00 C7 91");	// V15b
	csbk("BE 10 65 00 00 00 00 00 00 00 BC F9");	// V16b
	CHECK(M.st.status - s0 == 2 && M.st.frag_dropped == 0, "two statuses, %u", (unsigned)(M.st.status - s0));
	CHECK(M.state == CP_CAMPED && M.rest_lsn == 5, "nothing of interest");
}

static void test_wrong_slot(void)
{
	cfg_capplus(3);
	camp_on(3);	// repeater 2
	uint32_t s0 = M.st.status;
	csbk("BE 10 A4 80 3C 00 80 60 00 01 29 9F");	// V17a
	CHECK(M.rest_lsn == 4, "V17a: Rest LSN 4");
	csbk("BE 10 44 01 DD 00 00 00 00 00 D2 D4");	// V17b
	CHECK(M.rest_lsn == 4 && M.st.status == s0, "V17b: no status");
	CHECK(M.st.frag_dropped == 1, "orphan counted");
}

static void test_header_on_rest_slot(void)
{
	cfg_capplus(3);
	C.own_id = 21001;	// private calls off
	camp_on(3);
	CHECK(on(2, 0), "on repeater 2");
	uint8_t full[DMR_LC_FULL_BYTES], l[DMR_LC_BYTES];
	hex("07 10 00 00 52 09 04 52 0A 50 ED 7F", full, sizeof(full));	// V28
	CHECK(dmr_lc_decode_full(full, 0x96, l) == 0, "V28 RS");
	cp_ms_lc(&M, T, 1, CC, l, false);
	poll_all();
	CHECK(M.state == CP_CAMPED && M.rest_lsn == 4 && M.cfg->chans[M.on_chan].num == 2, "V28: Rest LSN 4");

	// With private calls on, the same header is followed on the slot it came on
	C.opts = CP_OPT_PRIVATE;
	camp_on(3);
	cp_ms_lc(&M, T, 1, CC, l, false);
	poll_all();
	CHECK(M.state == CP_FOLLOW && on(2, 1) && M.call.lsn == 3 && M.rest_lsn == 4 && M.call.voice, "V28 followed");
}

static void test_neighbor(void)
{
	cfg_lcp();
	start();
	CHECK(M.site == 1 && on(1, 0) && M.cfg->chans[M.on_chan].site == 1, "LCP starts on site 1");
	csbk("BB 10 E1 0A 21 31 00 00 00 00 A9 3C");	// V19
	CHECK(M.state == CP_CAMPED && M.rest_lsn == 1 && M.site == 1, "camped on site 1");
	CHECK(M.nbr.n == 2 && M.nbr.nbr[0].site == 2 && M.nbr.nbr[0].rest_lsn == 1 && M.nbr.nbr[1].site == 3 &&
	      M.nbr.nbr[1].rest_lsn == 1, "neighbors 2 and 3");
}

// --- The hunt ---

static void test_hunt_second(void)
{
	cfg_capplus(3);
	start();
	adv(50);
	CHECK(on(1, 0), "still on repeater 1 at 50 ms");
	adv(20);
	CHECK(on(2, 0), "quiet repeater left after 60 ms");
	// Repeater 2 is keyed: kept for the keyed dwell
	uint32_t t0 = M.tuned_ms;
	burst(1, CP_BURST_VOICE);
	adv(100);
	CHECK(on(2, 0), "keyed repeater kept");
	idle_status(1, 3);
	CHECK(M.state == CP_CAMPED && M.rest_lsn == 3 && on(2, 0) && T - t0 < CP_HUNT_KEYED_MS, "camped on LSN 3");

	// Keyed but nothing Cap+: left after 150 ms
	start();
	burst(1, CP_BURST_VOICE);
	adv(140);
	CHECK(on(1, 0), "keyed: 140 ms");
	adv(20);
	CHECK(on(2, 0), "keyed: left at 150 ms");
}

static void test_idle_pass(void)
{
	cfg_capplus(3);
	start();
	adv(3 * CP_HUNT_QUIET_MS + 10);
	CHECK(M.hunt_idle && on(1, 0), "idle pass from repeater 1");
	adv(CP_LOSS_MS - 100);
	CHECK(on(1, 0), "idle dwell");
	adv(110);
	CHECK(on(2, 0), "idle dwell over");
	adv(2 * CP_LOSS_MS + 10);
	CHECK(M.no_system && M.state == CP_HUNT && !M.hunt_idle && on(1, 0), "no system, again");
	CHECK(M.st.hunts == 1, "hunts %u", (unsigned)M.st.hunts);
	adv(3 * CP_HUNT_QUIET_MS + 10);
	adv(1500);
	idle_status(2, 1);	// the beacon
	CHECK(M.state == CP_CAMPED && M.rest_lsn == 1 && !M.no_system, "beacon in the idle pass");
}

static void test_loss(void)
{
	cfg_capplus(3);
	camp_on(2);	// repeater 1
	adv(CP_LOSS_MS - 1000);
	idle_status(1, 2);	// the beacon restarts the loss timer
	adv(CP_LOSS_MS - 100);
	CHECK(M.state == CP_CAMPED, "beacon kept it");
	adv(110);
	CHECK(M.state == CP_HUNT && on(2, 0) && M.st.hunts == 2, "lost: the next LSN (3) first");
	// From LSN 6 (repeater 3, the last): wraps to repeater 1
	camp_on(6);
	adv(CP_LOSS_MS + 10);
	CHECK(M.state == CP_HUNT && on(1, 0), "lost: wrapped to repeater 1");
	// From LSN 1: its own repeater (LSN 2) first
	camp_on(1);
	adv(CP_LOSS_MS + 10);
	CHECK(on(1, 0), "lost: LSN 2 on repeater 1");
	// The configured loss time
	C.loss_ms = 2000;
	camp_on(1);
	adv(2010);
	CHECK(M.state == CP_HUNT, "loss_ms 2000");
}

static void test_inactivity(void)
{
	cfg_capplus(3);
	cp_cfg_listen(&C, 3, true);
	camp_on(1);
	csbk("BE 10 E1 40 03 00 00 00 00 00 5D 19");	// V5: follow LSN 2
	for (int i = 0; i < 10; i++) {
		adv(300);
		burst(2, CP_BURST_IDLE);
	}
	CHECK(M.state == CP_FOLLOW, "bursts keep the call");
	adv(500);
	burst(1, CP_BURST_VOICE);	// the other slot is another call
	adv(510);
	CHECK(M.state == CP_CAMPED && M.rest_lsn == 1 && on(1, 0) && M.st.returns == 1, "inactive: back to rest");
}

static void test_call_end(void)
{
	cfg_capplus(3);
	cp_cfg_listen(&C, 3, true);
	cp_cfg_listen(&C, 7, true);
	camp_on(1);
	csbk("BE 10 E1 40 03 00 00 00 00 00 5D 19");	// V5: follow LSN 2
	// Talkers come and go on the same talkgroup
	lc(2, "00 00 00 00 00 03 00 00 2A", false);
	CHECK(M.call.src == 42 && M.call.voice, "talker 42");
	lc(2, "00 00 00 00 00 03 00 00 2B", false);
	CHECK(M.state == CP_FOLLOW && M.call.src == 43, "talker 43");
	lc(2, "00 00 00 00 00 03 00 00 2B", true);
	CHECK(M.state == CP_FOLLOW, "terminator: hang time");
	// A status on the other slot updates the Rest Channel only
	idle_status(1, 3);
	CHECK(M.state == CP_FOLLOW && M.rest_lsn == 3, "other slot's status");
	// A short LC as well
	adv(CP_SLC_LAG_MS);
	slc(5, 1);
	CHECK(M.state == CP_FOLLOW && M.rest_lsn == 5, "short LC");
	// The status on the followed slot ends it. The call of interest it lists is on a repeater not programmed: counted,
	// and back to the Rest Channel
	uint8_t pl[] = { 0x01, 0x07, 0x00, 0x00 };	// LSN 8 talkgroup 7
	status(2, 3, pl, sizeof(pl));
	CHECK(M.state == CP_CAMPED && M.rest_lsn == 3 && on(2, 0), "ended: state %d", M.state);
	CHECK(M.st.unmapped == 1 && M.unmapped_rpt == 4, "repeater 4 not programmed");
	// With repeater 4 programmed, that call is followed
	cfg_capplus(4);
	cp_cfg_listen(&C, 3, true);
	cp_cfg_listen(&C, 7, true);
	camp_on(1);
	csbk("BE 10 E1 40 03 00 00 00 00 00 5D 19");	// V5
	status(2, 3, pl, sizeof(pl));
	CHECK(M.state == CP_FOLLOW && M.call.lsn == 8 && M.call.dst == 7 && on(4, 2), "LSN 8 followed");
	idle_status(2, 3);
	CHECK(M.state == CP_CAMPED && M.rest_lsn == 3 && on(2, 0), "ended: to Rest LSN 3");
	// A status that still lists the call on its slot keeps it
	csbk("BE 10 E1 40 03 00 00 00 00 00 5D 19");	// V5: LSN 2 talkgroup 3
	CHECK(M.state == CP_FOLLOW && M.call.lsn == 2, "followed LSN 2");
	csbk("BE 10 E1 40 03 00 00 00 00 00 5D 19");
	CHECK(M.state == CP_FOLLOW && M.call.lsn == 2, "status listing the call");
	// Another talkgroup on the followed slot, not of interest: back to rest
	lc(2, "00 00 00 00 00 09 00 00 01", false);
	CHECK(M.state == CP_CAMPED, "other talkgroup on the slot");
}

static void test_allcall(void)
{
	cfg_capplus(3);
	cp_cfg_listen(&C, 3, true);
	C.opts = CP_OPT_ALLCALL;
	camp_on(1);
	csbk("BE 10 E1 40 03 00 00 00 00 00 5D 19");	// V5: follow LSN 2
	uint8_t pl[] = { 0x60, 0x03, 0xFF, 0x00, 0x00 };	// LSN 2 talkgroup 3, LSN 3 All Call
	status(1, 1, pl, sizeof(pl));
	CHECK(M.state == CP_FOLLOW && M.call.dst == CP_ALL_CALL && M.call.lsn == 3 && on(2, 1), "All Call preempts");
	CHECK(cp_ms_wants(&M, true, 255, false) && !cp_ms_wants(&M, true, 4, false) && cp_ms_wants(&M, true, 3, false),
	      "wants");
	C.opts = CP_OPT_EMERGENCY;
	CHECK(cp_ms_wants(&M, true, 4, true) && !cp_ms_wants(&M, true, 255, false), "emergency");
	C.opts = CP_OPT_MONITOR;
	CHECK(cp_ms_wants(&M, true, 4, false) && cp_ms_wants(&M, false, 999, false), "monitor");
	C.opts = 0;
	C.own_id = 5;
	CHECK(!cp_ms_wants(&M, false, 5, false), "private off");
}

static void test_unmapped(void)
{
	cfg_capplus(3);
	camp_on(1);
	int n = nact;
	idle_status(1, 9);	// repeater 5
	CHECK(M.state == CP_CAMPED && M.rest_lsn == 1 && nact == n, "stays");
	CHECK(M.st.unmapped == 1 && M.unmapped_rpt == 5, "counted, repeater 5");
	CHECK(cp_ms_chan(&M, 9) == -1 && cp_ms_chan(&M, 6) == 2, "cp_ms_chan");
	// While hunting: counted, the hunt goes on
	start();
	idle_status(1, 9);
	CHECK(M.state == CP_HUNT && M.st.unmapped == 1, "hunt: unmapped");
	// A revert channel is never a repeater the engine uses
	C.chans[1].flags = CP_CHAN_REVERT;
	CHECK(cp_ms_chan(&M, 3) == -1, "revert channel mapped");
}

static void test_other_systems(void)
{
	struct {
		const char *name;
		uint8_t csbk0, fid;
		uint32_t slco;
		cp_other_t kind;
	} k[] = {
		{ "Tier III Aloha", 0x99, 0x00, 0, CP_OTHER_TIER3 },
		{ "Tier III C_SYS_Parms", 0, 0, 2, CP_OTHER_TIER3 },
		{ "Tier III P_SYS_Parms", 0, 0, 3, CP_OTHER_TIER3 },
		{ "Connect Plus CSBK", 0x80, 0x06, 0, CP_OTHER_CONNECT_PLUS },
		{ "Connect Plus SLCO 9", 0, 0, 9, CP_OTHER_CONNECT_PLUS },
		{ "Connect Plus SLCO 10", 0, 0, 10, CP_OTHER_CONNECT_PLUS },
		{ "Capacity Max Aloha", 0x99, 0x10, 0, CP_OTHER_CAPMAX },
		{ "Capacity Max SLCO 14", 0, 0, 14, CP_OTHER_CAPMAX },
	};
	cfg_capplus(3);
	for (unsigned i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
		start();
		if (k[i].slco) {
			cp_ms_slc(&M, T, k[i].slco << 24);
			poll_all();
		} else {
			uint8_t d[CP_CSBK_BYTES] = { k[i].csbk0, k[i].fid };
			dmr_crc16_append(d, DMR_CRC_MASK_CSBK);
			csbk_cc(d, CC);
		}
		CHECK(M.other == k[i].kind && M.state == CP_HUNT && on(2, 0), "%s: other %d", k[i].name, M.other);
		adv(CP_OTHER_MS + 10);
		CHECK(M.other == CP_OTHER_NONE, "%s: still shown", k[i].name);
	}
	// FID 0 CSBKs that aren't an Aloha are only ignored
	start();
	uint8_t d[CP_CSBK_BYTES] = { 0xBD, 0x00 };
	dmr_crc16_append(d, DMR_CRC_MASK_CSBK);
	csbk_cc(d, CC);
	CHECK(M.other == CP_OTHER_NONE && on(1, 0), "FID 0 preamble");
}

static void test_accept_bad_crc(void)
{
	uint8_t a[CP_CSBK_BYTES];
	hex("BE 10 C1 00 00 00 00 00 00 00 35 7E", a, sizeof(a));	// V1 with its CRC damaged
	cfg_capplus(3);
	start();
	cp_ms_csbk(&M, T, 1, CC, a, false);
	cp_ms_csbk(&M, T, 1, CC, a, false);
	CHECK(M.state == CP_HUNT && M.st.crc_bad == 2 && M.st.crc_taken == 0, "off: never taken");

	C.opts = CP_OPT_ACCEPT_BAD_CRC;
	start();
	cp_ms_csbk(&M, T, 1, CC, a, false);
	CHECK(M.state == CP_HUNT && M.st.crc_bad == 1, "first failure dropped");
	cp_ms_csbk(&M, T, 1, CC, a, false);
	poll_all();
	CHECK(M.state == CP_CAMPED && M.st.crc_taken == 1 && M.rest_lsn == 1, "repeat taken");
	CHECK(!M.confirmed && M.st.csbk == 0, "a bad CRC doesn't confirm");

	// Among the last four failures only: four others push it out
	start();
	cp_ms_csbk(&M, T, 1, CC, a, false);
	for (uint8_t i = 0; i < 4; i++) {
		uint8_t b[CP_CSBK_BYTES];
		memcpy(b, a, sizeof(b));
		b[9] = (uint8_t)(i + 1u);
		cp_ms_csbk(&M, T, 1, CC, b, false);
	}
	cp_ms_csbk(&M, T, 1, CC, a, false);
	poll_all();
	CHECK(M.state == CP_HUNT && M.st.crc_taken == 0 && M.st.crc_bad == 6, "fifth back: not taken");

	// A dropped failure ends the open fragment sequence on its slot
	C.opts = 0;
	camp_on(5);
	csbk("BE 10 85 80 3C 00 80 10 00 01 CD 2C");	// V15a
	cp_ms_csbk(&M, T, 1, CC, a, false);
	csbk("BE 10 45 00 00 00 00 00 00 00 C7 91");	// V15b
	CHECK(M.st.frag_dropped == 2, "dropped %u", (unsigned)M.st.frag_dropped);
}

static void test_short_lc(void)
{
	cfg_capplus(3);
	// While hunting a short LC alone doesn't camp: the engine waits on the repeater it names for a status
	start();
	slc(4, 1);
	CHECK(M.state == CP_HUNT && M.probe && on(2, 0), "probe repeater 2");
	adv(CP_LOSS_MS - 100);
	CHECK(on(2, 0), "probe dwell");
	idle_status(2, 4);
	CHECK(M.state == CP_CAMPED && M.rest_lsn == 4, "confirmed by a status");
	// ... and gives up after the loss time
	start();
	adv(CP_HUNT_QUIET_MS);	// on repeater 2
	slc(6, 1);
	CHECK(on(3, 0), "probe repeater 3");
	adv(CP_LOSS_MS + 10);
	CHECK(M.state == CP_HUNT && !M.probe && on(3, 0), "probe over: the next candidate (repeater 3)");

	// Camped: a short LC moves the Rest Channel, unless a fresh status disagrees
	camp_on(1);
	adv(500);
	slc(2, 1);
	CHECK(M.state == CP_CAMPED && M.rest_lsn == 2, "short LC: LSN 2");
	idle_status(1, 2);
	adv(100);
	slc(3, 1);
	CHECK(M.rest_lsn == 2, "fresh status wins");
	adv(CP_SLC_LAG_MS);
	slc(3, 1);
	CHECK(M.rest_lsn == 3 && on(2, 0), "stale status: short LC taken");
	// The short LC restarts the loss timer
	adv(CP_LOSS_MS - 100);
	slc(3, 1);
	adv(200);
	CHECK(M.state == CP_CAMPED, "short LC kept the Rest Channel");
}

static void test_cc_and_known(void)
{
	cfg_capplus(3);
	camp_on(1);
	uint8_t d[CP_CSBK_BYTES];
	hex("BE 10 C2 00 00 00 00 00 00 00 00 00", d, sizeof(d));
	dmr_crc16_append(d, DMR_CRC_MASK_CSBK);
	csbk_cc(d, 2);
	CHECK(M.rest_lsn == 1 && M.st.foreign_cc == 1, "another color code");
	cp_ms_burst(&M, T, 1, 2, CP_BURST_VOICE);
	CHECK(M.st.foreign_cc == 2, "burst counted");

	uint32_t moves = M.st.rest_moves;
	csbk("BA 10 C1 3B 61 11 51 00 00 00 3D D6");	// V24
	csbk("BA 10 E1 3B 61 11 51 00 00 00 46 BE");	// V25
	CHECK(M.st.unknown == 2 && M.state == CP_CAMPED && M.rest_lsn == 1 && M.st.rest_moves == moves, "V24, V25");
	// A known PDU restarts the loss timer
	adv(CP_LOSS_MS - 100);
	csbk("BA 10 C1 3B 61 11 51 00 00 00 3D D6");
	adv(200);
	CHECK(M.state == CP_CAMPED, "V24 kept the Rest Channel");

	// A bad CRC preamble (V32) is dropped without the option
	uint8_t p[CP_CSBK_BYTES];
	hex("BD 10 80 02 00 02 8D 01 00 01 E6 41", p, sizeof(p));
	CHECK(!crc_ok(p), "V32");
	cp_ms_csbk(&M, T, 1, CC, p, false);
	CHECK(M.st.crc_bad == 1, "V32 dropped");
}

// --- Linked Capacity Plus ---

static void test_lcp_sites(void)
{
	cfg_lcp();
	start();
	uint8_t e[] = { 0x34, 0x21 };	// site 3 at LSN 4, site 2 at LSN 1
	neighbor(1, 1, 1, 2, e);
	CHECK(M.state == CP_CAMPED && M.nbr.n == 2 && M.nbr.nbr[0].site == 3, "learned");
	// The home site is lost: its active and idle passes, then the neighbors, site 3 from its hint (repeater 2)
	adv(CP_LOSS_MS + 10);
	CHECK(M.state == CP_HUNT && M.cfg->chans[M.on_chan].site == 1, "home site first");
	adv(2 * CP_HUNT_QUIET_MS + 2 * CP_LOSS_MS + 20);
	CHECK(M.hunt_nbr && M.cfg->chans[M.on_chan].site == 3 && on(2, 0), "site 3 repeater 2 first");
	// A status alone doesn't take another site
	idle_status(2, 4);
	CHECK(M.state == CP_HUNT && M.probe && M.pend_lsn == 4, "waits for the site number");
	// A neighbor CSBK with another site number: not this site
	neighbor(2, 4, 2, 0, NULL);
	CHECK(M.state == CP_HUNT && M.cfg->chans[M.on_chan].site == 3 && on(1, 0), "site 2's number: next candidate");
	adv(CP_HUNT_QUIET_MS);
	CHECK(M.cfg->chans[M.on_chan].site == 2 && on(1, 0), "then site 2");
	idle_status(1, 3);
	CHECK(M.state == CP_HUNT && on(2, 0), "site 2: waits on LSN 3");
	slc(3, 2);
	CHECK(M.state == CP_CAMPED && M.site == 2 && M.rest_lsn == 3 && on(2, 0) && M.nbr.n == 0, "site 2 by short LC");

	// Without learned neighbors: the other programmed sites in order, from their first repeater
	cfg_lcp();
	start();
	idle_status(1, 1);
	CHECK(M.state == CP_CAMPED && M.site == 1, "site 1 by status");
	adv(CP_LOSS_MS + 10);
	adv(2 * CP_HUNT_QUIET_MS + 2 * CP_LOSS_MS + 20);
	CHECK(M.hunt_nbr && M.cfg->chans[M.on_chan].site == 2 && on(1, 0), "site 2 repeater 1");
	neighbor(1, 2, 2, 0, NULL);
	CHECK(M.state == CP_CAMPED && M.site == 2 && M.rest_lsn == 2 && on(1, 0), "site 2 by its neighbor CSBK");

	// A whole neighbor round with nothing: back to the home site
	cfg_lcp();
	start();
	idle_status(1, 1);
	adv(CP_LOSS_MS + 10);
	adv(2 * CP_HUNT_QUIET_MS + 2 * CP_LOSS_MS + 20);
	adv(4 * CP_HUNT_QUIET_MS + 4 * CP_LOSS_MS + 20);
	CHECK(!M.hunt_nbr && M.cfg->chans[M.on_chan].site == 1, "home again");

	// Camped: another site's short LC and neighbor CSBK aren't taken
	cfg_lcp();
	start();
	idle_status(1, 1);
	adv(CP_SLC_LAG_MS);
	slc(2, 3);
	CHECK(M.rest_lsn == 1, "another site's short LC");
	neighbor(1, 2, 3, 0, NULL);
	CHECK(M.rest_lsn == 1 && M.nbr.n == 0, "another site's neighbor CSBK");
}

static void test_wrap(void)
{
	// The clock wraps during a camp
	cfg_capplus(3);
	start();
	T = 0xFFFFFF00u;
	idle_status(1, 1);
	adv(CP_LOSS_MS - 100);
	CHECK(M.state == CP_CAMPED && T < 0x10000u, "wrapped: still camped");
	adv(110);
	CHECK(M.state == CP_HUNT, "wrapped: lost");
}

static void test_stop(void)
{
	cfg_capplus(3);
	start();
	cp_ms_stop(&M);
	cp_act_t a;
	CHECK(!cp_ms_poll(&M, T, &a) && M.state == CP_OFF, "stopped");
	idle_status(1, 1);
	CHECK(M.state == CP_OFF, "input after stop");
}

int main(void)
{
	test_camp_from_idle();
	test_rest_moves();
	test_follow_on_status();
	test_not_of_interest();
	test_lsn_9_16();
	test_private();
	test_individual_data();
	test_fragments();
	test_wrong_slot();
	test_header_on_rest_slot();
	test_neighbor();
	test_hunt_second();
	test_idle_pass();
	test_loss();
	test_inactivity();
	test_call_end();
	test_allcall();
	test_unmapped();
	test_other_systems();
	test_accept_bad_crc();
	test_short_lc();
	test_cc_and_known();
	test_lcp_sites();
	test_wrap();
	test_stop();
	printf("cpMsTest: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
