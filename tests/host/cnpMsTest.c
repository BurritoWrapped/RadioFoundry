// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The Connect Plus receive engine (core/dmr/trunk/cnp_ms): every sequence of docs/spec/connect-plus.md 8.3 on its
// codeplug (Network ID 141, site 9 with LCN 1 the control channel repeater and LCNs 2, 3 and 15; talkgroups 10 and
// 1216; own ID 3), then the rest of section 4 and 5: the priority of the receive list, another call on the slot, a
// wrong repeater, other systems, and the hunt over neighbor sites after a loss.
//
//   make -C tests/host cnpMsTest && (cd tests/host && ./cnpMsTest)
#include <stdio.h>
#include <string.h>
#include "dmr/trunk/cnp_ms.h"
#include "dmr/call/dmr_lc.h"

static int failures;
static int checks;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } while (0)

#define CC		1u
#define HZ(lcn)		(451000000u + 25000u * (lcn))

static cnp_cfg_t cfg;
static cnp_ms_t m;
static uint32_t now;
static trbo_act_t last;		// the last tune
static int tunes;

// The spec's short LCs (8.2), and an SLCO 10 or 9 word for any network and site
#define V9		0xA08D090u
#define V10		0x908D090u
static uint32_t slc_word(bool control, uint16_t net, uint8_t site)
{
	return ((control ? 0xAu : 0x9u) << 24) | ((uint32_t)net << 12) | ((uint32_t)site << 4);
}

static void chan(uint8_t site, uint8_t lcn, bool control)
{
	trbo_chan_t *c = &cfg.chans[cfg.nchans++];
	*c = (trbo_chan_t){ .site = site, .num = lcn, .cc = CC, .flags = control ? CNP_CHAN_CONTROL : 0u,
			    .rx_hz = HZ(lcn) + 1000000u * site, .tx_hz = 0 };
}

// The 8.3 codeplug
static void codeplug(void)
{
	memset(&cfg, 0, sizeof cfg);
	cfg.network = 141;
	cfg.own_id = 3;
	cfg.opts = CNP_OPT_PRIVATE;
	chan(9, 1, true);
	chan(9, 2, false);
	chan(9, 3, false);
	chan(9, 15, false);
	cfg.ntg = 2;
	cfg.tg[0] = 10;
	cfg.tg[1] = 1216;
}

static void drain(void)
{
	trbo_act_t a;
	while (cnp_ms_poll(&m, now, &a)) {
		if (a.type == TRBO_ACT_TUNE) {
			last = a;
			tunes++;
		}
	}
}

static void start(void)
{
	now = 1000;
	tunes = 0;
	cnp_ms_start(&m, &cfg, now);
	drain();
}

static void slc(uint32_t w)
{
	now += 30;
	cnp_ms_slc(&m, now, w);
	drain();
}

static void bytes(const char *s, uint8_t d[CNP_CSBK_BYTES])
{
	for (unsigned i = 0; i < CNP_CSBK_BYTES; i++, s += 3) {
		unsigned v;
		sscanf(s, "%2x", &v);
		d[i] = (uint8_t)v;
	}
}

static void csbk_in(const uint8_t d[CNP_CSBK_BYTES], uint8_t slot, bool crc_ok)
{
	now += 30;
	cnp_ms_csbk(&m, now, slot, CC, d, crc_ok);
	drain();
}

static void csbk(const char *s, uint8_t slot)
{
	uint8_t d[CNP_CSBK_BYTES];
	bytes(s, d);
	csbk_in(d, slot, true);
}

// A voice grant (3.3) with its CRC
static void grant(uint32_t src, uint32_t dst, uint8_t lcn, uint8_t slot, uint8_t type, uint8_t on)
{
	uint8_t d[CNP_CSBK_BYTES] = { 0x83, CNP_FID, (uint8_t)(src >> 16), (uint8_t)(src >> 8), (uint8_t)src,
				      (uint8_t)(dst >> 16), (uint8_t)(dst >> 8), (uint8_t)dst,
				      (uint8_t)((lcn << 4) | ((slot - 1u) << 3)), type };
	uint16_t crc = dmr_crc_ccitt(d, 10) ^ DMR_CRC_MASK_CSBK;
	d[10] = (uint8_t)(crc >> 8);
	d[11] = (uint8_t)crc;
	csbk_in(d, on, true);
}

// ms of time: the control channel's short LC every 120 ms when cc, else nothing
static void run(uint32_t ms, bool cc)
{
	for (uint32_t t = 0; t < ms; t += 20) {
		now += 20;
		if (cc && t % 120 == 0) {
			cnp_ms_slc(&m, now, V9);
		}
		drain();
	}
}

// Burst kind on slot every 60 ms for ms
static void bursts(uint8_t slot, trbo_burst_t kind, uint32_t ms)
{
	for (uint32_t t = 0; t < ms; t += 60) {
		now += 60;
		cnp_ms_burst(&m, now, slot, CC, kind);
		drain();
	}
}

static void lc(uint8_t slot, bool group, uint32_t dst, uint32_t src, bool term)
{
	uint8_t l[9] = { group ? 0x00 : 0x03, 0x00, 0x00, (uint8_t)(dst >> 16), (uint8_t)(dst >> 8), (uint8_t)dst,
			 (uint8_t)(src >> 16), (uint8_t)(src >> 8), (uint8_t)src };
	now += 60;
	cnp_ms_lc(&m, now, slot, CC, l, term);
	drain();
}

static bool tuned_to(uint8_t lcn, uint8_t slot)
{
	return last.chan.num == lcn && last.slot == slot;
}

// Camped on LCN 1, its control slot 1 (V9 twice, then a neighbor list on slot 1)
static void camped(void)
{
	start();
	slc(V9);
	slc(V9);
	csbk("81 06 01 07 2B 39 1F 00 00 08 C9 4D", 1);	// V3
	CHECK(m.state == TRBO_CAMPED && m.ctl_slot == 1, "not camped on slot 1");
}

// Following talkgroup 10 on LCN 1 slot 2, the control carrier's other slot
static void following_slot2(void)
{
	camped();
	grant(100, 10, 1, 2, CNP_CALL_GROUP, 1);
	CHECK(m.state == TRBO_FOLLOW && tuned_to(1, 2), "not on LCN 1 slot 2");
}

// --- 8.3 ---

static void test_camp(void)
{
	codeplug();
	start();
	CHECK(m.state == TRBO_HUNT && tunes == 1 && tuned_to(1, 0), "Camp: the hunt starts on LCN 1, both slots");
	slc(V9);
	CHECK(m.state == TRBO_HUNT, "Camp: one word camped");
	slc(V9);
	CHECK(m.state == TRBO_CAMPED && m.ctl_slot == 0 && m.on_slot == 0 && cfg.chans[m.ctl_chan].num == 1,
	      "Camp: state %d slot %u", m.state, m.ctl_slot);
	CHECK(m.site == 9 && m.confirmed, "Camp: site");

	// Camp on CSBK: one SLCO 10, then V3 on slot 1
	start();
	slc(V9);
	csbk("81 06 01 07 2B 39 1F 00 00 08 C9 4D", 1);
	CHECK(m.state == TRBO_CAMPED && m.ctl_slot == 1 && tuned_to(1, 1), "Camp on CSBK: state %d slot %u", m.state,
	      m.ctl_slot);
	static const uint8_t want[] = { 1, 7, 43, 57, 31 };
	CHECK(m.nbr.n == 5 && memcmp(m.nbr.site, want, 5) == 0, "Camp on CSBK: neighbors");

	// A CSBK alone confirms nothing
	start();
	csbk("81 06 01 07 2B 39 1F 00 00 08 C9 4D", 1);
	CHECK(m.state == TRBO_HUNT, "a CSBK alone camped");
	// Two different SLCO 10 words are not "in a row"
	start();
	slc(V9);
	slc(slc_word(true, 141, 8));
	slc(V9);
	CHECK(m.state == TRBO_HUNT, "two different words camped");
}

static void test_wrong(void)
{
	codeplug();
	start();
	int t0 = tunes;
	slc(slc_word(true, 142, 9));
	CHECK(m.state == TRBO_HUNT && tunes == t0, "Wrong network: moved on one word");
	slc(slc_word(true, 142, 9));
	CHECK(m.state == TRBO_HUNT && tunes == t0 + 1 && m.other == TRBO_OTHER_NETWORK && m.other_net == 142,
	      "Wrong network: other %d net %u", m.other, m.other_net);
	// The note goes after a while
	run(CNP_OTHER_MS + 100, false);
	CHECK(m.other == TRBO_OTHER_NONE, "Wrong network: note kept");

	// Network ID 0 takes any
	cfg.network = 0;
	start();
	slc(slc_word(true, 142, 9));
	slc(slc_word(true, 142, 9));
	CHECK(m.state == TRBO_CAMPED, "network 0: not camped");
	cfg.network = 141;

	// Traffic repeater: V10 twice
	start();
	t0 = tunes;
	slc(V10);
	slc(V10);
	CHECK(m.state == TRBO_HUNT && tunes == t0 + 1, "Traffic repeater: state %d", m.state);

	// Nothing for the dwell: next candidate; a whole pass with nothing is "no system"
	start();
	t0 = tunes;
	run(CNP_HUNT_DWELL_MS + 20, false);
	CHECK(m.state == TRBO_HUNT && tunes == t0 + 1 && m.no_system, "dwell: tunes %d", tunes - t0);

	// Bad CRC: dropped and counted
	camped();
	t0 = tunes;
	uint8_t d[CNP_CSBK_BYTES];
	bytes("83 06 02 4D E7 01 D0 77 10 03 C2 CB", d);	// V8
	cfg.opts |= CNP_OPT_MONITOR;	// even a call it would follow
	csbk_in(d, 1, false);
	CHECK(m.state == TRBO_CAMPED && m.st.crc_bad == 1 && tunes == t0, "Bad CRC");
	cfg.opts &= (uint16_t)~CNP_OPT_MONITOR;

	// Other systems while hunting: next candidate, the kind kept
	start();
	t0 = tunes;
	csbk("BE 10 C1 00 00 00 00 00 00 00 35 7D", 1);	// a Capacity Plus System Status
	CHECK(m.other == TRBO_OTHER_CAPPLUS && tunes == t0 + 1, "Capacity Plus not told");
	start();
	slc(0x2000000u);
	CHECK(m.other == TRBO_OTHER_TIER3, "Tier III not told");
	start();
	m.cfg = &cfg;
	now += 30;
	cnp_ms_csbk(&m, now, 1, CC + 1u, d, true);	// another color code: ignored
	CHECK(m.st.foreign_cc == 1, "color code");
}

static void test_follow(void)
{
	codeplug();
	camped();
	grant(113114, 1216, 2, 2, CNP_CALL_GROUP, 1);	// V2
	CHECK(m.state == TRBO_FOLLOW && tuned_to(2, 2) && m.call.group && m.call.dst == 1216, "Follow group");

	// Not of interest
	cfg.ntg = 1;
	camped();
	int t0 = tunes;
	csbk("83 06 01 B9 DA 00 04 C0 28 02 AA FF", 1);	// V2
	CHECK(m.state == TRBO_CAMPED && tunes == t0 && m.grant.dst == 1216 && m.st.grants == 1, "Not of interest");
	cfg.ntg = 2;

	// Same carrier
	following_slot2();

	// A grant heard on the control carrier's other slot is not the control channel's (7)
	camped();
	t0 = tunes;
	grant(100, 10, 2, 1, CNP_CALL_GROUP, 2);
	CHECK(m.state == TRBO_CAMPED && tunes == t0, "a grant on the traffic slot followed");

	// Private: on, V5 followed; off, not; V1 (not ours) not
	camped();
	csbk("83 06 00 00 65 00 00 03 F8 03 BA 6B", 1);	// V5
	CHECK(m.state == TRBO_FOLLOW && tuned_to(15, 2) && !m.call.group && m.call.dst == 3, "Private");
	cfg.opts = 0;
	camped();
	csbk("83 06 00 00 65 00 00 03 F8 03 BA 6B", 1);
	CHECK(m.state == TRBO_CAMPED, "Private off: followed");
	cfg.opts = CNP_OPT_PRIVATE;
	camped();
	csbk("83 06 02 4D E7 01 D0 77 10 03 C2 CA", 1);	// V1
	CHECK(m.state == TRBO_CAMPED, "V1 followed");
	// Monitor follows it
	cfg.opts |= CNP_OPT_MONITOR;
	camped();
	csbk("83 06 02 4D E7 01 D0 77 10 03 C2 CA", 1);
	CHECK(m.state == TRBO_FOLLOW && tuned_to(1, 1), "monitor: V1 not followed");
	cfg.opts = CNP_OPT_PRIVATE;

	// Unmapped: LCN 3 removed
	cfg.chans[2].num = 4;
	camped();
	t0 = tunes;
	csbk("83 06 00 00 64 00 00 0A 30 02 EE 86", 1);	// V4
	CHECK(m.state == TRBO_CAMPED && tunes == t0 && m.st.unmapped == 1 && m.unmapped_lcn == 3, "Unmapped");
	cfg.chans[2].num = 3;

	// Data: counted, stay
	camped();
	t0 = tunes;
	csbk("86 06 00 00 65 18 00 00 00 00 8D 37", 1);	// V6
	CHECK(m.state == TRBO_CAMPED && tunes == t0 && m.st.data == 1, "Data");

	// Data on the followed slot
	following_slot2();
	bursts(2, TRBO_BURST_VOICE, 300);
	bursts(2, TRBO_BURST_DATA, 60);
	CHECK(m.state == TRBO_CAMPED && tuned_to(1, 1) && m.st.returns == 1, "Data on the followed slot");
	// A data grant on the control channel for the followed slot (heard from the same carrier)
	following_slot2();
	csbk("86 06 00 00 65 18 00 00 00 00 8D 37", 1);	// V6: LCN 1 slot 2
	CHECK(m.state == TRBO_CAMPED && tuned_to(1, 1), "data grant for the followed slot");

	// Release on the followed slot; on another slot it is not ours
	following_slot2();
	bursts(2, TRBO_BURST_VOICE, 300);
	csbk("8C 06 00 00 65 00 00 00 00 00 1F 81", 1);	// V7 on the control slot
	CHECK(m.state == TRBO_FOLLOW, "Release on the control slot");
	csbk("8C 06 00 00 65 00 00 00 00 00 1F 81", 2);	// V7 on the followed slot
	CHECK(m.state == TRBO_CAMPED && tuned_to(1, 1) && m.st.releases == 2, "Release");
}

static void test_hang(void)
{
	codeplug();
	camped();
	csbk("83 06 00 00 64 00 00 0A 30 02 EE 86", 1);	// V4: LCN 3 slot 1
	CHECK(m.state == TRBO_FOLLOW && tuned_to(3, 1), "V4");
	lc(1, true, 10, 100, false);
	bursts(1, TRBO_BURST_VOICE, 600);
	lc(1, true, 10, 100, true);			// the terminator
	CHECK(m.call.voice && m.call.src == 100, "voice");
	bursts(1, TRBO_BURST_IDLE, CNP_HANG_MS - 120);	// the repeater's hang: sync, no voice
	CHECK(m.state == TRBO_FOLLOW, "Hang time: left early");
	bursts(1, TRBO_BURST_IDLE, 180);
	CHECK(m.state == TRBO_CAMPED && tuned_to(1, 1), "Hang time: still following");

	// Re-grant: the same grant within the hold, then after it; a new talker; another LCN
	csbk("83 06 00 00 64 00 00 0A 30 02 EE 86", 1);	// V4
	CHECK(m.state == TRBO_CAMPED && m.st.held == 1, "Re-grant: followed again");
	run(CNP_REGRANT_MS, true);
	csbk("83 06 00 00 64 00 00 0A 30 02 EE 86", 1);	// V4 after the hold
	CHECK(m.state == TRBO_FOLLOW && tuned_to(3, 1), "Re-grant: not followed after the hold");
	run(CNP_TRAFFIC_LOSS_MS + 40, false);		// the repeater dekeys
	CHECK(m.state == TRBO_CAMPED && tuned_to(1, 1), "traffic loss");
	grant(102, 10, 3, 1, CNP_CALL_GROUP, 1);	// V4 with source 102
	CHECK(m.state == TRBO_FOLLOW && tuned_to(3, 1) && m.call.grant_src == 102, "Re-grant: new talker not followed");
	run(CNP_TRAFFIC_LOSS_MS + 40, false);
	grant(102, 10, 3, 1, CNP_CALL_GROUP, 1);
	CHECK(m.state == TRBO_CAMPED && m.st.held == 2, "held grant followed");
	grant(102, 10, 2, 1, CNP_CALL_GROUP, 1);	// another LCN: a new call
	CHECK(m.state == TRBO_FOLLOW && tuned_to(2, 1), "another LCN not followed");

	// Another call takes the slot: back
	lc(1, true, 77, 5, false);
	CHECK(m.state == TRBO_CAMPED, "another call kept");

	// A wrong repeater: SLCO 9 of another network, twice
	csbk("83 06 01 B9 DA 00 04 C0 28 02 AA FF", 1);	// V2
	CHECK(m.state == TRBO_FOLLOW, "V2");
	slc(slc_word(false, 142, 9));
	CHECK(m.state == TRBO_FOLLOW, "one word: left");
	slc(slc_word(false, 142, 9));
	CHECK(m.state == TRBO_CAMPED && m.st.wrong_rpt == 1, "wrong repeater kept");
}

// Priority (4.3): on the control carrier's other slot, a grant of a talkgroup higher in the list takes over; a lower
// one doesn't
static void test_priority(void)
{
	codeplug();
	camped();
	grant(100, 1216, 1, 2, CNP_CALL_GROUP, 1);
	CHECK(m.state == TRBO_FOLLOW && m.call.dst == 1216, "1216");
	grant(101, 10, 2, 1, CNP_CALL_GROUP, 1);
	CHECK(m.state == TRBO_FOLLOW && m.call.dst == 10 && tuned_to(2, 1), "a higher talkgroup didn't take over");
	codeplug();
	camped();
	grant(100, 10, 1, 2, CNP_CALL_GROUP, 1);
	grant(101, 1216, 2, 1, CNP_CALL_GROUP, 1);
	CHECK(m.state == TRBO_FOLLOW && m.call.dst == 10 && tuned_to(1, 2), "a lower talkgroup took over");
}

// Loss (4.6) and multi-site (5): the lost control channel first, then the site's other one, then the neighbors in the
// list's order, each confirmed only with its own site number
static void test_loss(void)
{
	codeplug();
	camped();
	run(CNP_LOSS_MS + 40, false);
	CHECK(m.state == TRBO_HUNT && tuned_to(1, 0), "Loss: hunt, LCN 1 first");

	memset(&cfg, 0, sizeof cfg);
	cfg.network = 141;
	cfg.ntg = 1;
	cfg.tg[0] = 10;
	chan(9, 1, true);	// 0
	chan(9, 4, true);	// 1
	chan(43, 2, true);	// 2
	chan(7, 1, true);	// 3
	chan(9, 2, false);	// 4
	start();
	CHECK(tuned_to(1, 0) && last.chan.site == 9, "start");
	run(CNP_HUNT_DWELL_MS + 20, false);
	CHECK(tuned_to(4, 0), "the site's second control channel repeater");
	slc(V9);
	slc(V9);
	csbk("81 06 01 07 2B 39 1F 00 00 08 C9 4D", 1);	// neighbors 1, 7, 43, 57, 31
	CHECK(m.state == TRBO_CAMPED && cfg.chans[m.ctl_chan].num == 4, "camped on LCN 4");
	run(CNP_LOSS_MS + 40, false);
	CHECK(m.state == TRBO_HUNT && tuned_to(4, 0), "lost first");
	run(CNP_HUNT_DWELL_MS + 20, false);
	CHECK(tuned_to(1, 0) && last.chan.site == 9, "then the site's other");
	run(CNP_HUNT_DWELL_MS + 20, false);
	CHECK(tuned_to(1, 0) && last.chan.site == 7, "then neighbor 7 (the list's order)");
	slc(V9);	// site 9's word on site 7's repeater: not the site programmed
	slc(V9);
	CHECK(m.state == TRBO_HUNT && tuned_to(2, 0) && last.chan.site == 43, "then neighbor 43");
	slc(slc_word(true, 141, 43));
	slc(slc_word(true, 141, 43));
	CHECK(m.state == TRBO_CAMPED && m.site == 43 && m.nbr.n == 0, "site 43");
	// A grant for an LCN only site 9 has: unmapped here
	csbk("83 06 00 00 64 00 00 0A 48 02 00 00", 1);	// LCN 4
	CHECK(m.state == TRBO_CAMPED && m.unmapped_lcn == 4, "site 9's LCN on site 43");
	// SLCO 10 of another site on the camped carrier, twice: hunt
	slc(slc_word(true, 141, 44));
	CHECK(m.state == TRBO_CAMPED, "one word hunted");
	slc(slc_word(true, 141, 44));
	CHECK(m.state == TRBO_HUNT, "changed hands");
}

int main(void)
{
	test_camp();
	test_wrong();
	test_follow();
	test_hang();
	test_priority();
	test_loss();
	printf("cnpMsTest: %d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
