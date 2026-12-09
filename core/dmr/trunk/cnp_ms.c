// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The Connect Plus receive engine (see cnp_ms.h). Procedures from docs/spec/connect-plus.md 4 and 5. Every timer
// compares unsigned differences of the now_ms the caller gives, so the clock may wrap.
#include <string.h>
#include "dmr/trunk/cnp_ms.h"

#define NONE		0xFFu
// Octet 0 opcodes and FIDs of other systems (2): the Tier III Aloha, Capacity Plus's System Status and neighbor CSBKs
// and Capacity Max's Aloha. Short LC SLCOs: Tier III's C_SYS_Parms and P_SYS_Parms, Capacity Max's, Capacity Plus's
#define FID_STD		0x00u
#define FID_MOTOROLA	0x10u
#define OP_ALOHA	0x19u
#define OP_CP_STATUS	0x3Eu
#define OP_CP_NEIGHBOR	0x3Bu
#define SLCO_SYS_PARMS	2u
#define SLCO_P_PARMS	3u
#define SLCO_CAPMAX	14u
#define SLCO_CP_REST	15u
// Ranks of a call of interest (4.3): a listened talkgroup by its place in the list, a private call to this radio, any
// other call (monitor)
#define RANK_TG		1000
#define RANK_PRIVATE	500
#define RANK_MONITOR	1

static uint16_t loss_ms(const cnp_ms_t *m)
{
	return m->cfg->loss_ms ? m->cfg->loss_ms : (uint16_t)CNP_LOSS_MS;
}

static const trbo_chan_t *cur(const cnp_ms_t *m)
{
	return &m->cfg->chans[m->on_chan];
}

static bool control(const trbo_chan_t *c)
{
	return (c->flags & CNP_CHAN_CONTROL) != 0;
}

// The programmed repeater for lcn on site: -1 when none (a grant to it is not followed, 4.2)
static int chan_on(const cnp_ms_t *m, uint8_t site, uint8_t lcn)
{
	if (lcn == 0 || lcn > CNP_LCN_MAX) {
		return -1;
	}
	for (uint8_t i = 0; i < m->cfg->nchans; i++) {
		const trbo_chan_t *c = &m->cfg->chans[i];
		if (c->num == lcn && c->site == site) {
			return i;
		}
	}
	return -1;
}

int cnp_ms_chan(const cnp_ms_t *m, uint8_t lcn)
{
	return chan_on(m, m->site, lcn);
}

// --- Actions: a tune not yet taken is replaced by the next one ---

static void tune(cnp_ms_t *m, uint32_t now, uint8_t ci, uint8_t slot)
{
	m->on_chan = ci;
	m->on_slot = slot;
	m->tuned_ms = now;
	m->slc_n = 0;		// short LC words in a row count on one carrier
	m->slc10_ok = false;
	m->csbk_slot = 0;
	trbo_act_t a = { .type = TRBO_ACT_TUNE, .chan = m->cfg->chans[ci], .slot = slot };
	if (m->nact > 0 && m->act[m->nact - 1u].type == TRBO_ACT_TUNE) {
		m->act[m->nact - 1u] = a;
	} else if (m->nact < sizeof(m->act) / sizeof(m->act[0])) {
		m->act[m->nact++] = a;
	}
}

// --- Which calls to follow (4.3) ---

static int tg_index(const cnp_ms_t *m, uint32_t tg)
{
	for (uint8_t i = 0; i < m->cfg->ntg && i < CNP_TG_MAX; i++) {
		if (m->cfg->tg[i] == tg) {
			return i;
		}
	}
	return -1;
}

static bool private_ours(const cnp_ms_t *m, uint32_t dst)
{
	return (m->cfg->opts & CNP_OPT_PRIVATE) && m->cfg->own_id != 0 && dst == m->cfg->own_id;
}

bool cnp_ms_wants(const cnp_ms_t *m, uint8_t type, uint32_t dst)
{
	if (dst == 0) {
		return false;
	}
	if (m->cfg->opts & CNP_OPT_MONITOR) {
		return true;
	}
	if (type == CNP_CALL_PRIVATE) {
		return private_ours(m, dst);
	}
	// Group, and a call type the spec doesn't know taken as group (3.3, U)
	return tg_index(m, dst) >= 0;
}

// The rank of a call of interest, 0 when it isn't one: the receive list's order first (4.3)
static int rank(const cnp_ms_t *m, bool group, uint32_t dst)
{
	if (!cnp_ms_wants(m, group ? CNP_CALL_GROUP : CNP_CALL_PRIVATE, dst)) {
		return 0;
	}
	int i = group ? tg_index(m, dst) : -1;
	if (i >= 0) {
		return RANK_TG - i;
	}
	return !group && private_ours(m, dst) ? RANK_PRIVATE : RANK_MONITOR;
}

// --- States ---

static bool listed(const cnp_ms_t *m, uint8_t ci)
{
	for (uint8_t i = 0; i < m->hn; i++) {
		if (m->hl[i] == ci) {
			return true;
		}
	}
	return false;
}

static void add(cnp_ms_t *m, uint8_t ci)
{
	if (ci < m->cfg->nchans && control(&m->cfg->chans[ci]) && !listed(m, ci) && m->hn < CNP_CHANS_MAX) {
		m->hl[m->hn++] = ci;
	}
}

// A site's control channel repeaters in codeplug order
static void add_site(cnp_ms_t *m, uint8_t site)
{
	for (uint8_t i = 0; i < m->cfg->nchans; i++) {
		if (m->cfg->chans[i].site == site) {
			add(m, i);
		}
	}
}

// The candidates (4.1, 5): first (the lost control channel, NONE for none), the site's control channel repeaters,
// the neighbor sites' (a list heard within its lifetime), then every other programmed site's
static void build(cnp_ms_t *m, uint32_t now, uint8_t first)
{
	m->hn = 0;
	m->hunt_i = 0;
	if (first != NONE) {
		add(m, first);
	}
	add_site(m, m->site);
	if (m->nbr.n > 0 && now - m->nbr_ms < CNP_NBR_LIFE_MS) {
		for (uint8_t i = 0; i < m->nbr.n; i++) {
			add_site(m, m->nbr.site[i]);	// a hint only: a site above 63 may not fit the entry (3.6)
		}
	}
	for (uint8_t i = 0; i < m->cfg->nchans; i++) {
		add(m, i);
	}
}

static void hunt_tune(cnp_ms_t *m, uint32_t now)
{
	if (m->hunt_i < m->hn) {
		tune(m, now, m->hl[m->hunt_i], 0);
	}
}

static void hunt_start(cnp_ms_t *m, uint32_t now, uint8_t first)
{
	m->state = TRBO_HUNT;
	m->st.hunts++;
	build(m, now, first);
	hunt_tune(m, now);
}

static void hunt_next(cnp_ms_t *m, uint32_t now)
{
	if (++m->hunt_i < m->hn) {
		hunt_tune(m, now);
		return;
	}
	// A whole pass confirmed nothing: "no system" for the user, and the hunt goes on (4.1)
	m->no_system = true;
	build(m, now, NONE);
	hunt_tune(m, now);
}

// Camp on repeater ci, slot (0 until a CSBK shows the control slot), 4.1
static void camp(cnp_ms_t *m, uint32_t now, uint8_t ci, uint8_t slot)
{
	uint8_t site = m->cfg->chans[ci].site;
	if (site != m->site) {
		memset(&m->nbr, 0, sizeof(m->nbr));	// another site's neighbors
		m->site = site;
	}
	m->state = TRBO_CAMPED;
	m->ctl_chan = ci;
	m->ctl_slot = slot;
	m->confirmed = true;
	m->no_system = false;
	m->other = TRBO_OTHER_NONE;
	m->heard_ms = now;
	if (m->on_chan != ci || m->on_slot != slot) {
		tune(m, now, ci, slot);
	}
}

static void follow(cnp_ms_t *m, uint32_t now, uint8_t ci, const cnp_grant_t *g)
{
	m->state = TRBO_FOLLOW;
	memset(&m->call, 0, sizeof(m->call));
	m->call.group = g->type != CNP_CALL_PRIVATE;
	m->call.dst = g->dst;
	m->call.src = m->call.grant_src = g->src;
	m->call.lcn = g->lcn;
	m->call.slot = g->slot;
	m->call.start_ms = now;
	m->voice_ms = m->sync_ms = now;
	m->hold = false;
	m->st.followed++;
	tune(m, now, ci, g->slot);
}

// Back to the control channel (4.4). The call left is held against its repeated grant
static void go_cc(cnp_ms_t *m, uint32_t now)
{
	if (m->state == TRBO_FOLLOW) {
		m->st.returns++;
		m->hold = true;
		m->hold_lcn = m->call.lcn;
		m->hold_slot = m->call.slot;
		m->hold_dst = m->call.dst;
		m->hold_src = m->call.grant_src;
		m->hold_ms = now;
	}
	if (m->ctl_chan >= m->cfg->nchans) {
		hunt_start(m, now, NONE);
		return;
	}
	m->state = TRBO_CAMPED;
	m->heard_ms = now;
	tune(m, now, m->ctl_chan, m->ctl_slot);
}

static void other_sys(cnp_ms_t *m, uint32_t now, trbo_other_t kind)
{
	m->other = kind;
	m->other_ms = now;
	// Another system on this frequency: not a Connect Plus control channel, so the hunt moves on (2)
	if (m->state == TRBO_HUNT) {
		hunt_next(m, now);
	}
}

// The re-grant hold (4.4): the grant of the call just left, same LCN, slot, destination and source
static bool held(const cnp_ms_t *m, uint32_t now, const cnp_grant_t *g)
{
	return m->hold && now - m->hold_ms < CNP_REGRANT_MS && g->lcn == m->hold_lcn && g->slot == m->hold_slot &&
	       g->dst == m->hold_dst && g->src == m->hold_src;
}

// A voice grant on the control channel (4.2, 4.3). following: the radio is on a call (on the control carrier's other
// slot): it leaves it only for a call of higher rank
static void grant_in(cnp_ms_t *m, uint32_t now, const cnp_grant_t *g, bool following)
{
	m->grant = *g;
	m->st.grants++;
	if (g->lcn == 0 || g->lcn > CNP_LCN_MAX) {
		m->st.unknown++;	// LCN 0 was never seen: invalid (1.2)
		return;
	}
	bool group = g->type != CNP_CALL_PRIVATE;
	if (following) {
		if (g->lcn == m->call.lcn && g->slot == m->call.slot && g->dst == m->call.dst) {
			m->call.grant_src = g->src;	// the call followed, perhaps a new talker
			return;
		}
		if (rank(m, group, g->dst) <= rank(m, m->call.group, m->call.dst)) {
			return;
		}
	} else if (!cnp_ms_wants(m, g->type, g->dst)) {
		return;
	}
	if (held(m, now, g)) {
		m->st.held++;
		return;
	}
	int ci = chan_on(m, m->site, g->lcn);
	if (ci < 0) {
		m->st.unmapped++;
		m->unmapped_lcn = g->lcn;
		return;
	}
	follow(m, now, (uint8_t)ci, g);
}

// A good FID 0x06 CSBK on the control slot while camped, or (following) while the radio listens on its carrier
static void control_csbk(cnp_ms_t *m, uint32_t now, uint8_t op, const uint8_t d[CNP_CSBK_BYTES])
{
	bool following = m->state == TRBO_FOLLOW;
	m->heard_ms = now;
	switch (op) {
	case CNP_OP_VOICE_GRANT: {
		cnp_grant_t g;
		cnp_grant_parse(d, &g);
		grant_in(m, now, &g, following);
		return;
	}
	case CNP_OP_NEIGHBOR:
		cnp_neighbor_parse(d, &m->nbr);
		m->nbr_ms = now;
		return;
	case CNP_OP_DATA_GRANT: {
		cnp_data_grant_t g;
		cnp_data_grant_parse(d, &g);
		m->st.data++;
		// The followed slot now carries data: the voice call there ended (3.4)
		if (following && g.lcn == m->call.lcn && g.slot == m->call.slot) {
			go_cc(m, now);
		}
		return;
	}
	case CNP_OP_RELEASE:
		m->st.releases++;	// on the control slot: another slot's, not acted on (3.5)
		return;
	default:
		m->st.unknown++;	// registration, affiliation, files, data revert windows, unknown (3.2)
		return;
	}
}

// --- Input ---

void cnp_ms_start(cnp_ms_t *m, const cnp_cfg_t *cfg, uint32_t now_ms)
{
	memset(m, 0, sizeof(*m));
	m->cfg = cfg;
	m->ctl_chan = NONE;
	m->site = cfg->home_site;
	for (uint8_t i = 0; m->site == 0 && i < cfg->nchans; i++) {
		if (control(&cfg->chans[i])) {
			m->site = cfg->chans[i].site;
		}
	}
	hunt_start(m, now_ms, NONE);
}

void cnp_ms_stop(cnp_ms_t *m)
{
	m->state = TRBO_OFF;
	m->nact = 0;
}

// Bursts with another color code than the repeater's are ignored and counted (4.1)
static bool cc_ok(cnp_ms_t *m, uint8_t cc)
{
	if (m->state == TRBO_OFF || m->cfg == NULL || m->cfg->nchans == 0) {
		return false;
	}
	if (cc != cur(m)->cc) {
		m->st.foreign_cc++;
		return false;
	}
	return true;
}

void cnp_ms_csbk(cnp_ms_t *m, uint32_t now_ms, uint8_t slot, uint8_t cc, const uint8_t csbk[CNP_CSBK_BYTES], bool crc_ok)
{
	if (!cc_ok(m, cc)) {
		return;
	}
	if (!crc_ok) {
		m->st.crc_bad++;
		return;
	}
	uint8_t op;
	if (!cnp_csbk_op(csbk, &op)) {
		uint8_t o = csbk[0] & 0x3Fu;
		if (csbk[1] == FID_STD && o == OP_ALOHA) {
			other_sys(m, now_ms, TRBO_OTHER_TIER3);
		} else if (csbk[1] == FID_MOTOROLA && (o == OP_CP_STATUS || o == OP_CP_NEIGHBOR)) {
			other_sys(m, now_ms, TRBO_OTHER_CAPPLUS);
		} else if (csbk[1] == FID_MOTOROLA && o == OP_ALOHA) {
			other_sys(m, now_ms, TRBO_OTHER_CAPMAX);
		}
		return;
	}
	m->st.csbk++;
	switch (m->state) {
	case TRBO_HUNT:
		if (slot == 1 || slot == 2) {
			m->csbk_slot = slot;
		}
		if (!m->slc10_ok) {
			return;	// a CSBK alone confirms nothing: the short LC says which system and site (4.1)
		}
		// One SLCO 10 of this system and site plus a good FID 0x06 CSBK: camp, the CSBK's slot the control slot
		camp(m, now_ms, m->on_chan, m->csbk_slot);
		if (m->ctl_slot == 0 || slot == m->ctl_slot) {
			control_csbk(m, now_ms, op, csbk);
		}
		return;
	case TRBO_CAMPED:
		if (m->ctl_slot == 0 && (slot == 1 || slot == 2)) {
			// The slot that carries the FID 0x06 CSBKs is the control channel (4.1)
			m->ctl_slot = slot;
			tune(m, now_ms, m->ctl_chan, slot);
		}
		if (slot != m->ctl_slot && slot != 0) {
			return;	// the carrier's other slot is a traffic channel: its CSBKs are not the control channel's (7)
		}
		control_csbk(m, now_ms, op, csbk);
		return;
	case TRBO_FOLLOW:
		if (slot == m->on_slot) {
			// On the followed slot: a release ends the call there (3.5). Grants heard on a traffic channel are
			// never acted on (3.3, 7)
			if (op == CNP_OP_RELEASE) {
				m->st.releases++;
				go_cc(m, now_ms);
			}
			return;
		}
		if (m->on_chan == m->ctl_chan && slot == m->ctl_slot && slot != 0) {
			control_csbk(m, now_ms, op, csbk);	// the control channel, heard from its carrier's other slot
		}
		return;
	default:
		return;
	}
}

void cnp_ms_slc(cnp_ms_t *m, uint32_t now_ms, uint32_t slc)
{
	if (m->state == TRBO_OFF || m->cfg == NULL || m->cfg->nchans == 0) {
		return;
	}
	// Words in a row with the same content (4.1): an 8-bit CRC lets a corrupt word through now and then (2)
	m->slc_n = slc == m->slc_word && m->slc_n < 0xFFu ? (uint8_t)(m->slc_n + 1u) : 1u;
	m->slc_word = slc;
	bool twice = m->slc_n >= CNP_CONFIRM_WORDS;
	cnp_slc_t s;
	if (!cnp_slc_parse(slc, &s)) {
		uint8_t slco = (uint8_t)((slc >> 24) & 0x0Fu);
		if (slco == SLCO_SYS_PARMS || slco == SLCO_P_PARMS) {
			other_sys(m, now_ms, TRBO_OTHER_TIER3);
		} else if (slco == SLCO_CAPMAX) {
			other_sys(m, now_ms, TRBO_OTHER_CAPMAX);
		} else if (slco == SLCO_CP_REST && ((slc >> 16) & 0xFFu) == FID_MOTOROLA) {
			other_sys(m, now_ms, TRBO_OTHER_CAPPLUS);
		}
		return;
	}
	m->st.slc++;
	m->heard_site = s.site;
	bool net_ok = m->cfg->network == 0 || s.network == m->cfg->network;
	switch (m->state) {
	case TRBO_HUNT:
		if (!net_ok) {
			if (twice) {
				// Another Connect Plus network: next candidate at once, kept for the user (4.1)
				m->other_net = s.network;
				other_sys(m, now_ms, TRBO_OTHER_NETWORK);
			}
			return;
		}
		if (!s.control || s.site != cur(m)->site) {
			// A traffic repeater, or a control channel of another site than the one programmed (5): next
			if (twice) {
				hunt_next(m, now_ms);
			}
			return;
		}
		m->slc10_ok = true;
		if (twice || m->csbk_slot != 0) {
			camp(m, now_ms, m->on_chan, m->csbk_slot);
		}
		return;
	case TRBO_CAMPED:
		if (net_ok && s.control && s.site == m->site) {
			m->heard_ms = now_ms;
		} else if (s.control && twice) {
			hunt_start(m, now_ms, NONE);	// the carrier changed hands (4.2)
		}
		return;
	case TRBO_FOLLOW:
		if (net_ok && s.site == m->site) {
			if (s.control && m->on_chan == m->ctl_chan) {
				m->heard_ms = now_ms;
			}
		} else if (twice) {
			m->st.wrong_rpt++;	// the granted LCN's repeater is another network's or site's (4.4)
			go_cc(m, now_ms);
		}
		return;
	default:
		return;
	}
}

void cnp_ms_lc(cnp_ms_t *m, uint32_t now_ms, uint8_t slot, uint8_t cc, const uint8_t lc[9], bool terminator)
{
	if (!cc_ok(m, cc) || m->state != TRBO_FOLLOW || slot != m->on_slot) {
		return;
	}
	cnp_lc_t l;
	if (!cnp_lc_parse(lc, &l)) {
		return;
	}
	m->sync_ms = now_ms;
	if (l.group != m->call.group || l.dst != m->call.dst) {
		go_cc(m, now_ms);	// another call took the slot (4.4)
		return;
	}
	// The call granted (3.10); a terminator ends the over and starts the hang time
	m->voice_ms = now_ms;
	m->call.voice = true;
	if (l.src != 0) {
		m->call.src = l.src;
	}
	m->call.emergency = l.emergency;
	m->call.privacy = l.privacy;
	(void)terminator;
}

void cnp_ms_burst(cnp_ms_t *m, uint32_t now_ms, uint8_t slot, uint8_t cc, trbo_burst_t kind)
{
	if (!cc_ok(m, cc) || m->state != TRBO_FOLLOW || slot != m->on_slot) {
		return;
	}
	m->sync_ms = now_ms;
	if (kind == TRBO_BURST_VOICE) {
		m->voice_ms = now_ms;
		m->call.voice = true;
	} else if (kind == TRBO_BURST_DATA) {
		go_cc(m, now_ms);	// the slot carries data (4.4)
	}
}

bool cnp_ms_poll(cnp_ms_t *m, uint32_t now_ms, trbo_act_t *out)
{
	if (m->state == TRBO_OFF || m->cfg == NULL) {
		return false;
	}
	if (m->other != TRBO_OTHER_NONE && now_ms - m->other_ms >= CNP_OTHER_MS) {
		m->other = TRBO_OTHER_NONE;
	}
	if (m->hold && now_ms - m->hold_ms >= CNP_REGRANT_MS) {
		m->hold = false;
	}
	switch (m->state) {
	case TRBO_HUNT:
		if (m->hn > 0 && now_ms - m->tuned_ms >= CNP_HUNT_DWELL_MS) {
			hunt_next(m, now_ms);
		}
		break;
	case TRBO_CAMPED:
		if (now_ms - m->heard_ms >= loss_ms(m)) {
			hunt_start(m, now_ms, m->ctl_chan);	// the lost control channel first (4.6)
		}
		break;
	case TRBO_FOLLOW:
		if (now_ms - m->voice_ms >= CNP_HANG_MS || now_ms - m->sync_ms >= CNP_TRAFFIC_LOSS_MS) {
			go_cc(m, now_ms);
		}
		break;
	default:
		break;
	}
	if (m->nact == 0) {
		return false;
	}
	*out = m->act[0];
	m->nact--;
	for (uint8_t i = 0; i < m->nact; i++) {
		m->act[i] = m->act[i + 1u];
	}
	return true;
}
