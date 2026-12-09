// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// MOTOTRBO trunked systems and channels from the codeplug (radio_capplus.h, docs/spec/mototrbo-trunked-codeplug.md):
// system type 6 and channel kind 6 of the generic layer (codeplug_records.h, codeplug_tag.h), a Capacity Plus, Linked
// Capacity Plus or Connect Plus system by the block's kind octet. Receive only: nothing read here lets the radio
// transmit
#include <string.h>
#include "radio/radio_capplus.h"
#include "codeplug/codeplug.h"
#include "codeplug/codeplug_kv.h"
#include "codeplug/codeplug_records.h"

#if CONFIG_DMR_CAPPLUS
_Static_assert(RADIO_CP_SYSTEMS == CODEPLUG_SYSTEMS_RUN, "an imported system lands where the radio runs it");

// The type's block (1): kind, options, loss time, home site, fallback hold, Connect Plus's Network ID. Any of it may be
// missing: 0 is the default
#define BLOCK_LEN	8u
// The options a codeplug may set; LCP comes from the kind octet, never from the word. Connect Plus has no All Call,
// emergency flag in its grants or restricted access CSBKs (connect-plus.md 3.3, 7)
#define CP_OPTS		(CP_OPT_ALLCALL | CP_OPT_PRIVATE | CP_OPT_MONITOR | CP_OPT_EMERGENCY | CP_OPT_ACCEPT_BAD_CRC)
#define CNP_OPTS	(CNP_OPT_PRIVATE | CNP_OPT_MONITOR)
#define LOSS_MAX_S	65u		// loss_ms is 16 bits
#define CHAN_BODY	11u		// a repeater's body (2): number, receive Hz, transmit Hz, color code
#define REVERT_MAX	253u		// data revert channel numbers (capacity-plus.md 6.1)
#define TG_ALL		255u		// All Call
#define ID_MAX		0xFFFFu		// Cap+ radio IDs are 16 bits
#define CNP_ID_MAX	0xFFFFFFu	// Connect Plus IDs are 24 bits (connect-plus.md 1.1)
#define CNP_SITE_MAX	254u		// an entry's group 0xFF is the whole system's (channel-modes.md 7.2)

_Static_assert(CNP_TG_MAX >= CODEPLUG_LIST_LEN + 1u, "an RX group list and the contact fit");
_Static_assert(CNP_CHANS_MAX == CP_CHANS_MAX, "one limit for the editor's warning");

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)rd16(p) | ((uint32_t)rd16(p + 2) << 16); }

// System n's header, and its block into v (at most cap octets; v holds CODEPLUG_SYS_HDR more): the block's stored
// length, -1 when n is past the systems the radio runs, absent or not a Cap+ one
static int sys_read(uint8_t n, codeplug_system_t *h, uint8_t *v, uint16_t cap)
{
	if (n >= RADIO_CP_SYSTEMS) {
		return -1;
	}
	int len = codeplug_system(n, h, v, cap);
	return len >= 0 && h->type == CODEPLUG_SYSTYPE_DMR_CAPPLUS ? len : -1;
}

// The system kind of a block of len octets: an empty block is Capacity Plus. RADIO_CP_KINDS or more: a kind this
// build doesn't know, never run
static uint8_t sys_kind(const uint8_t *v, int len)
{
	return len >= 1 ? v[0] : RADIO_CP_KIND_CAPPLUS;
}

// Entry e with body r as a repeater of a system of kind into *c: false when it is skipped (2). Flag bit 0: on Capacity
// Plus a trunked repeater (clear: data revert), on Connect Plus a control channel repeater (clear: traffic only)
static bool chan_take(uint8_t kind, const codeplug_sys_entry_t *e, const uint8_t *r, trbo_chan_t *c)
{
	if (e->len < CHAN_BODY) {
		return false;
	}
	bool flag = (e->flags & CODEPLUG_ENTRY_CONTROL) != 0;
	uint16_t num = rd16(&r[0]);
	uint32_t rx = rd32(&r[2]);
	if (rx == 0 || num == 0) {
		return false;
	}
	uint8_t site = 0, flags;
	if (kind == RADIO_CP_KIND_CNP) {
		if (num > CNP_LCN_MAX || e->group == 0 || e->group > CNP_SITE_MAX) {
			return false;
		}
		site = e->group;
		flags = flag ? CNP_CHAN_CONTROL : 0u;
	} else {
		if (num > (flag ? CP_RPT_MAX : REVERT_MAX)) {
			return false;
		}
		if (kind == RADIO_CP_KIND_LCP) {
			if (e->group == 0 || e->group > CP_SITES_MAX) {
				return false;
			}
			site = e->group;
		}
		flags = flag ? 0u : CP_CHAN_REVERT;
	}
	*c = (trbo_chan_t){ .site = site, .num = (uint8_t)num, .cc = r[10] & 0x0Fu, .flags = flags, .rx_hz = rx,
			    .tx_hz = rd32(&r[6]) };
	return true;
}

// Whether a repeater taken makes the system usable: a trunked one on Capacity Plus, a control channel one on Connect
// Plus
static bool chan_key(uint8_t kind, const trbo_chan_t *c)
{
	return kind == RADIO_CP_KIND_CNP ? (c->flags & CNP_CHAN_CONTROL) != 0 : (c->flags & CP_CHAN_REVERT) == 0;
}

bool radio_cp_name(uint8_t n, char *name)
{
	uint8_t v[CODEPLUG_SYS_HDR];
	codeplug_system_t h;
	name[0] = '\0';
	if (sys_read(n, &h, v, 0) < 0) {
		return false;
	}
	memcpy(name, h.name, CODEPLUG_NAME_LEN + 1);
	return true;
}

bool radio_cp_load(uint8_t n, radio_cp_setup_t *s)
{
	uint8_t v[CODEPLUG_SYS_HDR + BLOCK_LEN];
	codeplug_system_t h;
	memset(s, 0, sizeof *s);
	int len = sys_read(n, &h, v, BLOCK_LEN);
	if (len < 0) {
		return false;
	}
	if (len < (int)BLOCK_LEN) {
		// a short block reads its missing fields as 0 (past it, v still holds the header it was read with)
		memset(&v[len], 0, BLOCK_LEN - (unsigned)len);
	}
	uint8_t kind = sys_kind(v, len);
	if (kind >= RADIO_CP_KINDS) {
		return false;
	}
	bool cnp = kind == RADIO_CP_KIND_CNP, lcp = kind == RADIO_CP_KIND_LCP;
	s->kind = kind;
	s->sys = n;
	uint16_t opts = len >= 3 ? rd16(&v[1]) : 0u;	// a word cut short reads as 0
	uint16_t loss = (uint16_t)((v[3] > LOSS_MAX_S ? LOSS_MAX_S : v[3]) * 1000u);
	uint8_t home = cnp ? (v[4] <= CNP_SITE_MAX ? v[4] : 0u) : lcp && v[4] <= CP_SITES_MAX ? v[4] : 0u;
	s->fb_hold_s = v[5];
	s->fb_chan = h.fb_chan;
	s->fb_check = h.fb_check;
	trbo_chan_t *chans;
	uint8_t *nchans;
	if (cnp) {
		cnp_cfg_t *c = &s->cnp;
		c->own_id = h.own_id <= CNP_ID_MAX ? h.own_id : 0u;	// 0: the channel's or the radio's (radio_cp_talk)
		c->opts = opts & CNP_OPTS;
		c->loss_ms = loss;
		c->network = len >= 8 ? rd16(&v[6]) & CNP_NETWORK_MAX : 0u;
		chans = c->chans;
		nchans = &c->nchans;
	} else {
		cp_cfg_t *c = &s->cfg;
		c->own_id = h.own_id <= ID_MAX ? (uint16_t)h.own_id : 0u;	// 0: the channel's or the radio's
		c->opts = (uint16_t)((opts & CP_OPTS) | (lcp ? CP_OPT_LCP : 0u));
		c->loss_ms = loss;
		chans = c->chans;
		nchans = &c->nchans;
	}

	// Repeaters in entry order, the first CP_CHANS_MAX taken
	codeplug_sys_entry_t e;
	uint8_t r[CHAN_BODY];
	int at = -1;
	bool key = false, home_found = false;
	while (*nchans < CP_CHANS_MAX && codeplug_sys_entry_next(&at, n, CODEPLUG_ENTRY_CHANNEL, &e, r, sizeof r) >= 0) {
		trbo_chan_t ch;
		if (!chan_take(kind, &e, r, &ch)) {
			continue;
		}
		chans[(*nchans)++] = ch;
		if (chan_key(kind, &ch)) {
			key = true;
			home_found = home_found || ch.site == home;
		}
	}
	// A home site with no trunked (Connect Plus: control channel) repeater: the first programmed
	if (cnp) {
		s->cnp.home_site = home_found ? home : 0u;
	} else {
		s->cfg.home_site = home_found ? home : 0u;
	}
	if (!key) {
		memset(s, 0, sizeof *s);
		return false;
	}
	return true;
}

// The checks of radio_cp_load without its buffer: the record, a known kind, a trunked (Connect Plus: control channel)
// repeater among the entries it takes
static bool usable(uint8_t n)
{
	uint8_t v[CODEPLUG_SYS_HDR + 1u], r[CHAN_BODY];
	codeplug_system_t h;
	int len = sys_read(n, &h, v, 1u);
	if (len < 0) {
		return false;
	}
	uint8_t kind = sys_kind(v, len);
	if (kind >= RADIO_CP_KINDS) {
		return false;
	}
	codeplug_sys_entry_t e;
	int at = -1;
	uint8_t taken = 0;
	while (taken < CP_CHANS_MAX && codeplug_sys_entry_next(&at, n, CODEPLUG_ENTRY_CHANNEL, &e, r, sizeof r) >= 0) {
		trbo_chan_t ch;
		if (!chan_take(kind, &e, r, &ch)) {
			continue;
		}
		if (chan_key(kind, &ch)) {
			return true;
		}
		taken++;
	}
	return false;
}

bool radio_cp_usable(uint8_t n)
{
	// Asked for each row of a list drawn and each channel stepped past, on the UI and radio tasks: kept per system
	// until the codeplug changes. One word (serial << 24, set << 16, systems known << 8, usable), stored whole: a
	// store another task loses only costs that task a check again
	static volatile uint32_t cache;
	if (n >= RADIO_CP_SYSTEMS) {
		return false;
	}
	uint32_t serial = codeplug_kv_serial(), c = cache, bit = 1u << n;
	if ((c >> 24) != serial || (c & 0x10000u) == 0u) {
		c = (serial << 24) | 0x10000u;	// set: a serial of 0 doesn't match a zeroed word
	}
	if ((c & (bit << 8)) == 0u) {
		c |= (bit << 8) | (usable(n) ? bit : 0u);
		cache = c;
	}
	return (c & bit) != 0u;
}

// A contact's talkgroup into the listen set: a group 1-255 (255 is All Call), or the All Call contact
static void listen_contact(cp_cfg_t *c, uint16_t index)
{
	contact_t ct;
	if (index == 0 || !codeplug_contact(index, &ct)) {
		return;
	}
	if (ct.type == CONTACT_GROUP && ct.id >= 1u && ct.id <= TG_ALL) {
		cp_cfg_listen(c, (uint8_t)ct.id, true);
	} else if (ct.type == CONTACT_ALL_CALL) {
		cp_cfg_listen(c, TG_ALL, true);
	}
}

// Connect Plus: a contact's group ID appended to the talkgroups, once (connect-plus.md 1.3, 4.3: the list's order is
// the priority). Connect Plus has no All Call
static void listen_cnp(cnp_cfg_t *c, uint16_t index)
{
	contact_t ct;
	if (index == 0 || !codeplug_contact(index, &ct) || ct.type != CONTACT_GROUP || ct.id == 0 || ct.id > CNP_ID_MAX) {
		return;
	}
	for (uint8_t i = 0; i < c->ntg; i++) {
		if (c->tg[i] == ct.id) {
			return;
		}
	}
	if (c->ntg < CNP_TG_MAX) {
		c->tg[c->ntg++] = ct.id;
	}
}

// The channel's RX group list into s. noinline, as own_id below: the list and the system header are never in one frame
// under a flash read (the startup task's stack check)
static __attribute__((noinline)) void talk_list(const channel_t *ch, radio_cp_setup_t *s, bool cnp)
{
	listen_list_t l;
	if (ch->listen_list != 0 && codeplug_listen_list(ch->listen_list, &l)) {
		for (uint8_t i = 0; i < l.count && i < CODEPLUG_LIST_LEN; i++) {
			if (cnp) {
				listen_cnp(&s->cnp, l.contacts[i]);
			} else {
				listen_contact(&s->cfg, l.contacts[i]);
			}
		}
	}
}

// The own ID: the system's, else the channel's DMR ID, else the radio's, each only when it fits the system's IDs (max:
// 16 bits on Capacity Plus, 24 on Connect Plus); 0 when none does. Read again from the record, so a channel's ID never
// outlives it on another channel of the system
static __attribute__((noinline)) uint32_t own_id(const channel_t *ch, uint8_t sys, uint32_t max)
{
	codeplug_system_t h;
	uint8_t v[CODEPLUG_SYS_HDR];
	uint32_t id = sys_read(sys, &h, v, 0) >= 0 ? h.own_id : 0u;
	if (id == 0 || id > max) {
		id = ch->dmr_id != 0 ? ch->dmr_id : codeplug_dmr_id();
	}
	return id <= max ? id : 0u;
}

void radio_cp_talk(const channel_t *ch, radio_cp_setup_t *s)
{
	bool cnp = s->kind == RADIO_CP_KIND_CNP;
	if (cnp) {
		s->cnp.ntg = 0;	// the last channel's go
	} else {
		memset(s->cfg.listen, 0, sizeof s->cfg.listen);
	}
	talk_list(ch, s, cnp);
	if (cnp) {
		listen_cnp(&s->cnp, ch->contact);
		s->cnp.own_id = own_id(ch, s->sys, CNP_ID_MAX);
	} else {
		listen_contact(&s->cfg, ch->contact);
		s->cfg.own_id = (uint16_t)own_id(ch, s->sys, ID_MAX);
	}
}

#endif
