// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// MOTOTRBO trunked systems and channels from the codeplug (core/radio/radio_capplus_cp.c,
// docs/spec/mototrbo-trunked-codeplug.md) on a simulated NOR flash: the shared vectors (tests/vectors/channel-modes.txt,
// also read by the Codeplug Editor's tests) for the system block and the repeater entries of every system kind; the
// header's own ID and fallback, absent records and records of another type or an unknown kind, entries in number order
// and past the ones the radio takes, a home site with no trunked repeater, when a system is usable; a channel's
// talkgroups and own ID, Capacity Plus's 8-bit set and Connect Plus's 24-bit list. Built a second time with
// CONFIG_DMR_CAPPLUS=0: the registry then says the kind isn't built
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "codeplug/codeplug.h"
#include "codeplug/codeplug_kv.h"
#include "codeplug/codeplug_modes.h"
#include "codeplug/codeplug_records.h"
#include "storage/storage.h"
#include "radio/radio_capplus.h"
#include "sim/sim_flash.h"

static int failures;

#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

void storage_lock(void) {}
void storage_unlock(void) {}

static band_t bands[] = { { 136000000, 174000000, true }, { 400000000, 480000000, true } };

const board_t board = { .name = "test", .bands = bands, .band_count = 2, .power_count = 9, .flash = &sim_flash };

// The registry row (channel-modes.md 4): kind and system type 6, built with the switch, a trunked kind either way
static void test_registry(void)
{
	CHECK(CODEPLUG_KIND_DMR_CAPPLUS == 6 && CODEPLUG_SYSTYPE_DMR_CAPPLUS == 6);
	CHECK(codeplug_kind_built(CODEPLUG_KIND_DMR_CAPPLUS) == (CONFIG_DMR_CAPPLUS != 0));
	CHECK(codeplug_systype_built(CODEPLUG_SYSTYPE_DMR_CAPPLUS) == (CONFIG_DMR_CAPPLUS != 0));
	CHECK(codeplug_kind_trunked(CODEPLUG_KIND_DMR_CAPPLUS));
	CHECK(strcmp(codeplug_kind_name(CODEPLUG_KIND_DMR_CAPPLUS), "TRBO") == 0);
	CHECK(strcmp(codeplug_systype_name(CODEPLUG_SYSTYPE_DMR_CAPPLUS), "TRBO") == 0);
}

#if CONFIG_DMR_CAPPLUS
#define FLASH_SIZE	0x200000u
#define EE		0x000000u
#define FL		0x020000u

static const hal_flash_map_t map = {
	.settings_addr = 0x11000u, .settings_size = 0x8000u, .journal_addr = 0x19000u,
	.openfw_eeprom = EE, .openfw_flash = FL, .openfw_end = FLASH_SIZE,
	.calibration_addr = 0x10000u, .calibration_size = 0x200u,
};

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }
static uint32_t h(const char *s) { return (uint32_t)strtoul(s, NULL, 16); }

static int unhex(const char *s, uint8_t *out, int max)
{
	if (strcmp(s, "-") == 0) {
		return 0;
	}
	int n = 0;
	while (s[0] != '\0' && s[1] != '\0' && n < max) {
		char b[3] = { s[0], s[1], 0 };
		out[n++] = (uint8_t)strtoul(b, NULL, 16);
		s += 2;
	}
	return n;
}

#define HDR		CODEPLUG_SYS_HDR
#define BODY		11
#define SYS(n)		((uint16_t)(CODEPLUG_KEY_SYSTEM + (n)))
#define ENTRY(n)	((uint16_t)(CODEPLUG_KEY_SYS_CHAN + (n)))
#define TRUNKED		CODEPLUG_ENTRY_CONTROL

// System n of type type: the generic header (no flags, no identity) and len octets of block
static void sys_rec(uint8_t n, uint8_t type, const char *name, uint32_t own_id, uint16_t fb_chan, uint16_t fb_check,
		    const uint8_t *block, int len)
{
	uint8_t v[HDR + 16];
	memset(v, 0, sizeof v);
	v[0] = type;
	v[2] = CODEPLUG_SHARE_WHOLE;
	put32(&v[4], own_id);
	put16(&v[8], fb_chan);
	put16(&v[10], fb_check);
	strncpy((char *)&v[12], name, 16);
	memcpy(&v[HDR], block, (size_t)len);
	CHECK(codeplug_kv_set(SYS(n), v, (uint16_t)(HDR + len)));
}

// A repeater entry (2) with this body
static void entry_raw(uint16_t key, uint8_t sys, uint8_t flags, uint8_t group, const uint8_t *body, int len)
{
	uint8_t r[CODEPLUG_SYS_ENTRY_HDR + 16];
	r[0] = sys;
	r[1] = CODEPLUG_ENTRY_CHANNEL;
	r[2] = group;
	r[3] = flags;
	memcpy(&r[CODEPLUG_SYS_ENTRY_HDR], body, (size_t)len);
	CHECK(codeplug_kv_set(key, r, (uint16_t)(CODEPLUG_SYS_ENTRY_HDR + len)));
}

static void rpt(uint16_t key, uint8_t sys, bool trunked, uint8_t site, uint16_t num, uint32_t rx, uint8_t cc)
{
	uint8_t b[BODY];
	put16(&b[0], num);
	put32(&b[2], rx);
	put32(&b[6], rx + 5000000u);
	b[10] = cc;
	entry_raw(key, sys, trunked ? TRUNKED : 0, site, b, BODY);
}

// radio_cp_usable on what the area holds now: its cache keys on an 8-bit serial, which a test that starts the flash
// over many times can bring back to a value it cached under, so the serial is moved past the last one asked under
static bool usable(uint8_t n)
{
	static int last = -1;
	static uint8_t flip;
	while (codeplug_kv_serial() == last) {
		flip ^= 1u;
		CHECK(codeplug_kv_set(0x0AFEu, &flip, 1));	// a radio-wide record of a kind nobody has
	}
	last = codeplug_kv_serial();
	return radio_cp_usable(n);
}

static void contact(uint16_t i, const char *name, uint32_t id, uint8_t type)
{
	contact_t c;
	memset(&c, 0, sizeof c);
	strcpy(c.name, name);
	c.id = id;
	c.type = type;
	CHECK(codeplug_set_contact(i, &c));
}

static void fresh(void)
{
	sim_flash_create(FLASH_SIZE, &map);
	CHECK(storage_init());
	codeplug_init();
}

// The shared vectors: the system block (cpsys) and the repeater entries (cpchan)
static void test_vectors(void)
{
	FILE *f = fopen("../vectors/channel-modes.txt", "r");
	CHECK(f != NULL);
	if (f == NULL) {
		return;
	}
	char line[256];
	int sys_n = 0, chan_n = 0;
	radio_cp_setup_t s;
	while (fgets(line, sizeof line, f) != NULL) {
		line[strcspn(line, "\r\n")] = '\0';
		char *w[12] = { 0 };
		int n = 0;
		char *rest = NULL;
		for (char *p = strtok_r(line, " ", &rest); p != NULL && n < 12; p = strtok_r(NULL, " ", &rest)) {
			w[n++] = p;
		}
		uint8_t b[64];
		if ((n == 8 || n == 3) && strcmp(w[0], "cpsys") == 0) {
			// with a trunked (control channel) repeater on every site, so the home site is the block's
			int before = failures;
			fresh();
			sys_rec(0, CODEPLUG_SYSTYPE_DMR_CAPPLUS, "V", 0, 0, 0, b, unhex(w[1], b, sizeof b));
			for (uint8_t i = 0; i < CP_SITES_MAX; i++) {
				rpt(ENTRY(i), 0, true, (uint8_t)(i + 1), 1, 450000000u + 25000u * i, 1);
			}
			if (n == 3) {
				CHECK(!radio_cp_load(0, &s) && !usable(0));	// a kind the radio doesn't know
			} else if (h(w[2]) == RADIO_CP_KIND_CNP) {
				CHECK(radio_cp_load(0, &s) && s.kind == RADIO_CP_KIND_CNP);
				CHECK(s.cnp.opts == h(w[3]) && s.cnp.loss_ms == h(w[4]) && s.cnp.home_site == h(w[5]));
				CHECK(s.fb_hold_s == h(w[6]) && s.cnp.network == h(w[7]));
			} else {
				CHECK(radio_cp_load(0, &s) && s.kind == h(w[2]));
				CHECK(((s.cfg.opts & CP_OPT_LCP) != 0) == (h(w[2]) == RADIO_CP_KIND_LCP));
				CHECK((s.cfg.opts & (uint16_t)~CP_OPT_LCP) == h(w[3]));
				CHECK(s.cfg.loss_ms == h(w[4]));
				CHECK(s.cfg.home_site == h(w[5]));
				CHECK(s.fb_hold_s == h(w[6]) && h(w[7]) == 0);
			}
			if (failures != before) {
				printf("  vector cpsys %s\n", w[1]);
			}
			sys_n++;
		} else if (n >= 6 && strcmp(w[0], "cpchan") == 0) {
			// the vector's entry first, then a trunked (control channel) one the radio always takes (a system needs
			// one to load)
			int before = failures;
			fresh();
			uint8_t kind = (uint8_t)h(w[1]);
			bool cnp = kind == RADIO_CP_KIND_CNP;
			sys_rec(0, CODEPLUG_SYSTYPE_DMR_CAPPLUS, "V", 0, 0, 0, &kind, 1);
			entry_raw(ENTRY(0), 0, (uint8_t)h(w[2]), (uint8_t)h(w[3]), b, unhex(w[4], b, sizeof b));
			rpt(ENTRY(1), 0, true, 1, 9, 460000000u, 0);
			CHECK(radio_cp_load(0, &s) && usable(0));
			const trbo_chan_t *chans = cnp ? s.cnp.chans : s.cfg.chans;
			uint8_t nchans = cnp ? s.cnp.nchans : s.cfg.nchans;
			bool taken = h(w[5]) != 0;
			CHECK(nchans == (taken ? 2 : 1));
			if (taken && n == 12) {
				const trbo_chan_t *c = &chans[0];
				CHECK(c->site == h(w[6]) && c->num == h(w[7]) && c->cc == h(w[8]));
				uint8_t flag = cnp ? CNP_CHAN_CONTROL : CP_CHAN_REVERT;
				CHECK(((c->flags & flag) != 0) == (h(w[9]) != 0));
				CHECK(c->rx_hz == h(w[10]) && c->tx_hz == h(w[11]));
			} else {
				CHECK(!taken && chans[0].num == 9);
			}
			if (failures != before) {
				printf("  vector cpchan %s %s %s %s\n", w[1], w[2], w[3], w[4]);
			}
			chan_n++;
		}
	}
	fclose(f);
	CHECK(sys_n >= 20 && chan_n >= 24);
}

// The header: name, own ID, fallback; absent, another type, past the systems run; an empty block is a Cap+ system
static void test_load(void)
{
	radio_cp_setup_t s;
	char name[CODEPLUG_NAME_LEN + 1];
	uint8_t blk[6] = { 0x01, 0x0B, 0x00, 7, 2, 45 };	// LCP, all call + private + emergency, 7 s, home 2, 45 s

	fresh();
	CHECK(!radio_cp_load(0, &s) && !usable(0) && !radio_cp_name(0, name) && name[0] == '\0');
	sys_rec(0, CODEPLUG_SYSTYPE_DMR_CAPPLUS, "Metro LCP", 1234, 9, 0x1234, blk, sizeof blk);
	rpt(ENTRY(0), 0, true, 1, 1, 451000000u, 1);
	rpt(ENTRY(1), 0, false, 1, 40, 452000000u, 1);
	rpt(ENTRY(2), 0, true, 2, 1, 453000000u, 3);
	CHECK(radio_cp_name(0, name) && strcmp(name, "Metro LCP") == 0);
	CHECK(radio_cp_load(0, &s) && usable(0));
	CHECK(s.sys == 0 && s.cfg.own_id == 1234 && s.fb_chan == 9 && s.fb_check == 0x1234 && s.fb_hold_s == 45);
	CHECK(s.cfg.opts == (CP_OPT_LCP | CP_OPT_ALLCALL | CP_OPT_PRIVATE | CP_OPT_EMERGENCY));
	CHECK(s.cfg.loss_ms == 7000 && s.cfg.home_site == 2 && s.cfg.nchans == 3);
	CHECK(s.cfg.chans[1].flags == CP_CHAN_REVERT && s.cfg.chans[1].num == 40 && s.cfg.chans[2].site == 2);
	for (unsigned i = 0; i < sizeof s.cfg.listen; i++) {
		CHECK(s.cfg.listen[i] == 0);	// no talkgroups until a channel gives them
	}

	// An own ID over 16 bits reads as none: the channel's or the radio's (radio_cp_talk)
	sys_rec(0, CODEPLUG_SYSTYPE_DMR_CAPPLUS, "Metro LCP", 70000, 0, 0, blk, sizeof blk);
	CHECK(radio_cp_load(0, &s) && s.cfg.own_id == 0);

	// A home site with no trunked repeater (site 1's only one becomes revert): the first programmed
	blk[4] = 3;
	sys_rec(0, CODEPLUG_SYSTYPE_DMR_CAPPLUS, "Metro LCP", 0, 0, 0, blk, sizeof blk);
	CHECK(radio_cp_load(0, &s) && s.cfg.home_site == 0);

	// No block at all: a Cap+ system following its channels' talkgroups only, the sites ignored
	sys_rec(1, CODEPLUG_SYSTYPE_DMR_CAPPLUS, "Cap", 0, 0, 0, blk, 0);
	rpt(ENTRY(3), 1, true, 5, 2, 454000000u, 4);
	CHECK(radio_cp_load(1, &s) && s.sys == 1 && s.cfg.opts == 0 && s.cfg.loss_ms == 0 && s.cfg.home_site == 0);
	CHECK(s.cfg.nchans == 1 && s.cfg.chans[0].site == 0 && s.cfg.chans[0].num == 2 && s.cfg.chans[0].cc == 4);

	// A block cut short after the kind: the rest reads as 0, whatever the header before it holds
	blk[0] = 0x01;
	sys_rec(1, CODEPLUG_SYSTYPE_DMR_CAPPLUS, "Cut", 0x0F0F0F0Fu, 0x0F0F, 0x0F0F, blk, 1);
	rpt(ENTRY(6), 1, true, 15, 1, 454000000u, 4);
	CHECK(radio_cp_load(1, &s) && s.cfg.opts == CP_OPT_LCP && s.cfg.loss_ms == 0 && s.cfg.home_site == 0);
	CHECK(s.fb_hold_s == 0 && s.cfg.own_id == 0 && s.fb_chan == 0x0F0F);

	// Another type: none of these
	sys_rec(2, CODEPLUG_SYSTYPE_DMR_TRUNK, "T3", 0, 0, 0, blk, sizeof blk);
	rpt(ENTRY(4), 2, true, 1, 1, 455000000u, 1);
	CHECK(!radio_cp_load(2, &s) && !usable(2) && !radio_cp_name(2, name));
	CHECK(s.sys == 0 && s.cfg.nchans == 0);

	// Past the systems the radio runs
	sys_rec(RADIO_CP_SYSTEMS, CODEPLUG_SYSTYPE_DMR_CAPPLUS, "Far", 0, 0, 0, blk, sizeof blk);
	rpt(ENTRY(5), RADIO_CP_SYSTEMS, true, 1, 1, 455000000u, 1);
	CHECK(!radio_cp_load(RADIO_CP_SYSTEMS, &s) && !usable(RADIO_CP_SYSTEMS) &&
	      !radio_cp_name(RADIO_CP_SYSTEMS, name));
	CHECK(sim_flash_violations() == 0);
}

// Usable: a trunked repeater among the first CP_CHANS_MAX entries taken; entries in number order whatever the order
// they were written in
static void test_usable(void)
{
	radio_cp_setup_t s;
	uint8_t cap = 0;

	fresh();
	sys_rec(0, CODEPLUG_SYSTYPE_DMR_CAPPLUS, "Data", 0, 0, 0, &cap, 1);
	rpt(ENTRY(0), 0, false, 0, 1, 451000000u, 1);
	CHECK(!usable(0) && !radio_cp_load(0, &s) && s.cfg.nchans == 0);
	// skipped entries don't count against the limit, revert ones do
	rpt(ENTRY(1), 0, true, 0, 0, 451000000u, 1);
	for (uint16_t i = 2; i < CP_CHANS_MAX + 1u; i++) {
		rpt(ENTRY(i), 0, false, 0, (uint16_t)(30 + i), 451000000u + i, 1);
	}
	rpt(ENTRY(CP_CHANS_MAX + 1u), 0, true, 0, 3, 459000000u, 1);	// the 33rd taken: past the limit
	CHECK(!usable(0) && !radio_cp_load(0, &s));
	rpt(ENTRY(CP_CHANS_MAX), 0, true, 0, 4, 458000000u, 1);	// the 32nd: taken
	CHECK(usable(0) && radio_cp_load(0, &s) && s.cfg.nchans == CP_CHANS_MAX);
	CHECK(s.cfg.chans[CP_CHANS_MAX - 1u].num == 4 && (s.cfg.chans[CP_CHANS_MAX - 1u].flags & CP_CHAN_REVERT) == 0);

	// number order: entry 61 written before entry 60
	fresh();
	sys_rec(3, CODEPLUG_SYSTYPE_DMR_CAPPLUS, "Order", 0, 0, 0, &cap, 1);
	rpt(ENTRY(61), 3, true, 0, 2, 452000000u, 1);
	rpt(ENTRY(60), 3, true, 0, 1, 451000000u, 1);
	CHECK(radio_cp_load(3, &s) && s.cfg.nchans == 2 && s.cfg.chans[0].num == 1 && s.cfg.chans[1].num == 2);
	CHECK(sim_flash_violations() == 0);
}

// The talkgroups: the RX group list's groups 1-255 and the All Call contact, and the contact's group; the own ID
static void test_talk(void)
{
	radio_cp_setup_t s;
	uint8_t cap = 0;

	fresh();
	contact(1, "TG 5", 5, CONTACT_GROUP);
	contact(2, "TG 300", 300, CONTACT_GROUP);
	contact(3, "All", 0, CONTACT_ALL_CALL);
	contact(4, "Joe", 31, CONTACT_PRIVATE);
	contact(5, "TG 7", 7, CONTACT_GROUP);
	contact(6, "TG 254", 254, CONTACT_GROUP);
	contact(7, "TG 256", 256, CONTACT_GROUP);
	listen_list_t l;
	memset(&l, 0, sizeof l);
	strcpy(l.name, "Ops");
	l.count = 5;
	l.contacts[0] = 1;
	l.contacts[1] = 2;
	l.contacts[2] = 3;
	l.contacts[3] = 4;
	l.contacts[4] = 7;
	CHECK(codeplug_set_listen_list(1, &l));
	sys_rec(0, CODEPLUG_SYSTYPE_DMR_CAPPLUS, "Cap", 0, 0, 0, &cap, 1);
	rpt(ENTRY(0), 0, true, 0, 1, 451000000u, 1);
	CHECK(radio_cp_load(0, &s));

	channel_t ch;
	memset(&ch, 0, sizeof ch);
	strcpy(ch.name, "Cap Ops");
	ch.listen_list = 1;
	ch.contact = 5;
	CHECK(codeplug_set_dmr_id(1234));
	radio_cp_talk(&ch, &s);
	CHECK(cp_cfg_listens(&s.cfg, 5) && cp_cfg_listens(&s.cfg, 7) && cp_cfg_listens(&s.cfg, 255));
	CHECK(!cp_cfg_listens(&s.cfg, 300 & 0xFF) && !cp_cfg_listens(&s.cfg, 31) && !cp_cfg_listens(&s.cfg, 256 & 0xFF));
	CHECK(s.cfg.own_id == 1234);

	// Another channel replaces them; its own DMR ID is the own ID
	ch.listen_list = 0;
	ch.contact = 6;
	ch.dmr_id = 4321;
	radio_cp_talk(&ch, &s);
	CHECK(cp_cfg_listens(&s.cfg, 254) && !cp_cfg_listens(&s.cfg, 5) && !cp_cfg_listens(&s.cfg, 255));
	CHECK(s.cfg.own_id == 4321);

	// A radio ID over 16 bits: none
	ch.dmr_id = 0;
	CHECK(codeplug_set_dmr_id(3100001));
	radio_cp_talk(&ch, &s);
	CHECK(s.cfg.own_id == 0);

	// The system's own ID wins over both
	sys_rec(0, CODEPLUG_SYSTYPE_DMR_CAPPLUS, "Cap", 77, 0, 0, &cap, 1);
	ch.dmr_id = 4321;
	radio_cp_talk(&ch, &s);
	CHECK(s.cfg.own_id == 77);
	CHECK(sim_flash_violations() == 0);
}

// Connect Plus (2): the Network ID, sites 1-254, LCNs 1-15, usable only with a control channel repeater; its talkgroups
// are the RX group list's and the contact's 24-bit IDs in order, once each; the own ID is 24 bits
static void test_cnp(void)
{
	radio_cp_setup_t s;
	uint8_t blk[8] = { RADIO_CP_KIND_CNP, 0x1F, 0x00, 0, 70, 20, 0x8D, 0x00 };	// all options, home site 70, net 141

	fresh();
	sys_rec(0, CODEPLUG_SYSTYPE_DMR_CAPPLUS, "Network", 9000001, 0, 0, blk, sizeof blk);
	rpt(ENTRY(0), 0, false, 70, 2, 451000000u, 1);	// a traffic repeater only: not usable
	CHECK(!radio_cp_load(0, &s) && !usable(0));
	rpt(ENTRY(1), 0, true, 70, 1, 452000000u, 1);
	rpt(ENTRY(2), 0, true, 9, 1, 453000000u, 2);
	CHECK(radio_cp_load(0, &s) && usable(0) && s.kind == RADIO_CP_KIND_CNP);
	CHECK(s.cnp.network == 141 && s.cnp.home_site == 70 && s.cnp.own_id == 9000001 && s.fb_hold_s == 20);
	CHECK(s.cnp.opts == (CNP_OPT_PRIVATE | CNP_OPT_MONITOR) && s.cnp.loss_ms == 0 && s.cnp.nchans == 3);
	CHECK(s.cnp.chans[0].flags == 0 && s.cnp.chans[1].flags == CNP_CHAN_CONTROL && s.cnp.chans[2].site == 9);
	// A home site with no control channel repeater: the first programmed
	blk[4] = 71;
	sys_rec(0, CODEPLUG_SYSTYPE_DMR_CAPPLUS, "Network", 0, 0, 0, blk, sizeof blk);
	CHECK(radio_cp_load(0, &s) && s.cnp.home_site == 0);

	// Talkgroups: the list's groups in order, once, 24-bit; the contact's last; no All Call, no private contacts
	contact(1, "TG 1216", 1216, CONTACT_GROUP);
	contact(2, "TG big", 0xFFFFFF, CONTACT_GROUP);
	contact(3, "All", 0, CONTACT_ALL_CALL);
	contact(4, "Joe", 31, CONTACT_PRIVATE);
	contact(5, "TG 10", 10, CONTACT_GROUP);
	listen_list_t l;
	memset(&l, 0, sizeof l);
	strcpy(l.name, "Net");
	l.count = 6;
	l.contacts[0] = 1;
	l.contacts[1] = 2;
	l.contacts[2] = 3;
	l.contacts[3] = 4;
	l.contacts[4] = 9;	// no such contact
	l.contacts[5] = 1;
	CHECK(codeplug_set_listen_list(1, &l));
	channel_t ch;
	memset(&ch, 0, sizeof ch);
	ch.listen_list = 1;
	ch.contact = 5;
	CHECK(codeplug_set_dmr_id(3100001));
	radio_cp_talk(&ch, &s);
	CHECK(s.cnp.ntg == 3 && s.cnp.tg[0] == 1216 && s.cnp.tg[1] == 0xFFFFFF && s.cnp.tg[2] == 10);
	CHECK(s.cnp.own_id == 3100001);		// the radio's: 24 bits fit
	// The system's own ID wins
	sys_rec(0, CODEPLUG_SYSTYPE_DMR_CAPPLUS, "Network", 77, 0, 0, blk, sizeof blk);
	radio_cp_talk(&ch, &s);
	CHECK(s.cnp.own_id == 77 && s.cnp.ntg == 3);
	// Another channel replaces the list
	ch.listen_list = 0;
	ch.contact = 1;
	radio_cp_talk(&ch, &s);
	CHECK(s.cnp.ntg == 1 && s.cnp.tg[0] == 1216);

	// An unknown kind: never used, its name still read
	char name[CODEPLUG_NAME_LEN + 1];
	blk[0] = 3;
	sys_rec(0, CODEPLUG_SYSTYPE_DMR_CAPPLUS, "Later", 0, 0, 0, blk, sizeof blk);
	CHECK(!radio_cp_load(0, &s) && !usable(0) && radio_cp_name(0, name));
	CHECK(sim_flash_violations() == 0);
}
#endif

int main(void)
{
	test_registry();
#if CONFIG_DMR_CAPPLUS
	test_vectors();
	test_load();
	test_usable();
	test_talk();
	test_cnp();
#endif
	if (failures) {
		printf("cpCodeplugTest: %d failure(s)\n", failures);
		return 1;
	}
	printf("cpCodeplugTest: all passed%s\n", CONFIG_DMR_CAPPLUS ? "" : " (CONFIG_DMR_CAPPLUS off)");
	return 0;
}
