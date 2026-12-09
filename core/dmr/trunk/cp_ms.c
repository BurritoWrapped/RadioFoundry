// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The Capacity Plus receive engine (see cp_ms.h). Procedures from docs/spec/capacity-plus.md 4 and 5. Every timer
// compares unsigned differences of the now_ms the caller gives, so the clock may wrap.
#include <string.h>
#include "dmr/trunk/cp_ms.h"

#define TG_LISTEN_MAX	254u

static uint16_t loss_ms(const cp_ms_t *m)
{
	return m->cfg->loss_ms ? m->cfg->loss_ms : (uint16_t)CP_LOSS_MS;
}

static bool lcp(const cp_ms_t *m)
{
	return (m->cfg->opts & CP_OPT_LCP) != 0;
}

static const cp_chan_t *cur(const cp_ms_t *m)
{
	return &m->cfg->chans[m->on_chan];
}

// The programmed repeater for lsn on site (LCP), or on any site (Cap+, whose channels carry no site): -1 when none
static int chan_on(const cp_ms_t *m, uint8_t site, uint8_t lsn)
{
	uint8_t rpt = cp_lsn_rpt(lsn);
	if (rpt == 0) {
		return -1;
	}
	for (uint8_t i = 0; i < m->cfg->nchans; i++) {
		const cp_chan_t *c = &m->cfg->chans[i];
		if (c->num == rpt && !(c->flags & CP_CHAN_REVERT) && (!lcp(m) || c->site == site)) {
			return i;
		}
	}
	return -1;
}

int cp_ms_chan(const cp_ms_t *m, uint8_t lsn)
{
	return chan_on(m, m->site, lsn);
}

static void unmapped(cp_ms_t *m, uint8_t lsn)
{
	m->st.unmapped++;
	m->unmapped_rpt = cp_lsn_rpt(lsn);
}

// --- Actions: a tune not yet taken is replaced by the next one ---

static void tune(cp_ms_t *m, uint32_t now, uint8_t ci, uint8_t slot)
{
	if (ci != m->on_chan) {
		cp_reasm_reset(&m->reasm);
	}
	m->on_chan = ci;
	m->on_slot = slot;
	m->tuned_ms = now;
	m->sync_seen = false;
	cp_act_t a = { .type = CP_ACT_TUNE, .chan = m->cfg->chans[ci], .slot = slot };
	if (m->nact > 0 && m->act[m->nact - 1u].type == CP_ACT_TUNE) {
		m->act[m->nact - 1u] = a;
	} else if (m->nact < sizeof(m->act) / sizeof(m->act[0])) {
		m->act[m->nact++] = a;
	}
}

// --- Which calls to follow (4.4) ---

bool cp_ms_wants(const cp_ms_t *m, bool group, uint32_t dst, bool emergency)
{
	uint16_t o = m->cfg->opts;
	if (dst == 0) {
		return false;
	}
	if (o & CP_OPT_MONITOR) {
		return true;
	}
	if (!group) {
		return (o & CP_OPT_PRIVATE) && m->cfg->own_id != 0 && dst == m->cfg->own_id;
	}
	if (dst == CP_ALL_CALL) {
		return (o & CP_OPT_ALLCALL) != 0;
	}
	if (emergency && (o & CP_OPT_EMERGENCY)) {
		return true;
	}
	return dst <= TG_LISTEN_MAX && cp_cfg_listens(m->cfg, (uint8_t)dst);
}

// A rank for the calls of interest (4.4): All Call, then a private call to this radio, then talkgroups by LSN.
// The status shows no emergency flag, and the receive list's order isn't kept, so LSN order stands in for it
static int rank(const cp_ms_t *m, bool group, uint32_t dst)
{
	if (!cp_ms_wants(m, group, dst, false)) {
		return 0;
	}
	if (group && dst == CP_ALL_CALL) {
		return 3;
	}
	return group ? 1 : 2;
}

typedef struct {
	uint8_t lsn;	// 0 = none
	bool group;
	uint32_t dst;
	int rank;
} pick_t;

static bool skipped(const cp_ms_t *m, uint8_t lsn, bool group, uint32_t dst)
{
	return m->skip_lsn == lsn && !group && dst == m->skip_dst;
}

// The best call of interest in a status, leaving out except_lsn
static pick_t pick(cp_ms_t *m, const cp_status_t *s, uint8_t except_lsn)
{
	pick_t p = { 0, false, 0, 0 };
	bool skip_listed = false;
	for (uint8_t i = 0; i < CP_LSN_MAP; i++) {
		uint8_t lsn = (uint8_t)(i + 1u);
		for (uint8_t k = 0; k < 2; k++) {
			bool group = k == 0;
			if (!((group ? s->group_map : s->indiv_map) & (1u << i))) {
				continue;
			}
			uint32_t dst = group ? s->tg[i] : s->indiv_id[i];
			if (skipped(m, lsn, group, dst)) {
				skip_listed = true;
				continue;
			}
			int r = rank(m, group, dst);
			if (lsn != except_lsn && r > p.rank) {
				p = (pick_t){ lsn, group, dst, r };
			}
		}
	}
	// The call left as data is gone once a whole status no longer lists it
	if (s->complete && !skip_listed) {
		m->skip_lsn = 0;
	}
	return p;
}

// --- States ---

static void hunt_tune(cp_ms_t *m, uint32_t now);

static void build_site(cp_ms_t *m, uint8_t site, uint8_t start_rpt)
{
	// This site's repeaters by repeater number (ties in programmed order), from start_rpt on, wrapping (4.2)
	uint8_t idx[CP_CHANS_MAX];
	uint8_t n = 0;
	for (uint8_t i = 0; i < m->cfg->nchans && n < CP_CHANS_MAX; i++) {
		const cp_chan_t *c = &m->cfg->chans[i];
		if ((c->flags & CP_CHAN_REVERT) || c->num == 0 || (lcp(m) && c->site != site)) {
			continue;
		}
		uint8_t j = n++;
		while (j > 0 && m->cfg->chans[idx[j - 1u]].num > c->num) {
			idx[j] = idx[j - 1u];
			j--;
		}
		idx[j] = i;
	}
	uint8_t first = 0;
	while (first < n && m->cfg->chans[idx[first]].num < start_rpt) {
		first++;
	}
	if (first == n) {
		first = 0;
	}
	for (uint8_t k = 0; k < n && m->hn < CP_CHANS_MAX; k++) {
		m->hl[m->hn++] = idx[(first + k) % n];
	}
}

static bool site_listed(const cp_ms_t *m, uint8_t site)
{
	for (uint8_t i = 0; i < m->hn; i++) {
		if (m->cfg->chans[m->hl[i]].site == site) {
			return true;
		}
	}
	return false;
}

// LCP: the neighbor sites learned from this site's neighbor CSBK, each from its Rest Channel hint on (5.2); with
// none learned, every other programmed site from its first repeater
static void build_nbr(cp_ms_t *m)
{
	if (m->nbr.site == m->site && m->nbr.n > 0) {
		for (uint8_t i = 0; i < m->nbr.n; i++) {
			const cp_nbr_t *b = &m->nbr.nbr[i];
			if (b->site != 0 && b->site != m->site && !site_listed(m, b->site)) {
				build_site(m, b->site, cp_lsn_rpt(b->rest_lsn));
			}
		}
		return;
	}
	for (uint8_t i = 0; i < m->cfg->nchans; i++) {
		uint8_t site = m->cfg->chans[i].site;
		if (site != 0 && site != m->site && !site_listed(m, site)) {
			build_site(m, site, 1);
		}
	}
}

static void build_round(cp_ms_t *m, uint8_t start_rpt)
{
	m->hn = 0;
	m->hunt_i = 0;
	m->hunt_idle = false;
	m->probe = false;
	m->pend_lsn = 0;
	m->round_heard = false;
	if (m->hunt_nbr) {
		build_nbr(m);
	} else {
		build_site(m, m->site, start_rpt);
	}
}

// The repeater after the last Rest Channel first: an idle system moves it to the next LSN unannounced (4.2, 4.6)
static void hunt_start(cp_ms_t *m, uint32_t now, bool next)
{
	uint8_t lsn = m->rest_lsn;
	if (next && lsn != 0) {
		lsn++;
	}
	m->state = CP_HUNT;
	m->st.hunts++;
	m->hunt_nbr = false;
	m->site_ok = 0;
	build_round(m, lsn ? cp_lsn_rpt(lsn) : 1u);
	hunt_tune(m, now);
}

static void hunt_tune(cp_ms_t *m, uint32_t now)
{
	if (m->hunt_i < m->hn) {
		tune(m, now, m->hl[m->hunt_i], 0);
	}
}

// The next candidate: the active pass, then the idle pass over the same list, then (LCP) the other round
static void hunt_next(cp_ms_t *m, uint32_t now)
{
	m->probe = false;
	m->pend_lsn = 0;
	if (++m->hunt_i < m->hn) {
		hunt_tune(m, now);
		return;
	}
	if (!m->hunt_idle && m->hn > 0) {
		m->hunt_idle = true;
		m->hunt_i = 0;
		hunt_tune(m, now);
		return;
	}
	if (!m->round_heard && !m->hunt_nbr) {
		m->no_system = true;
	}
	for (uint8_t tries = 0; tries < 2; tries++) {
		// LCP: the home site, then its neighbors (5.2), and back
		m->hunt_nbr = lcp(m) && !m->hunt_nbr;
		uint8_t lsn = m->rest_lsn ? (uint8_t)(m->rest_lsn + 1u) : 1u;
		build_round(m, cp_lsn_rpt(lsn));
		if (m->hn > 0) {
			break;
		}
	}
	hunt_tune(m, now);
}

// Camp on lsn's repeater, both slots (4.3). False when no programmed repeater has it
static bool camp(cp_ms_t *m, uint32_t now, uint8_t lsn)
{
	int ci = chan_on(m, m->site, lsn);
	if (ci < 0) {
		unmapped(m, lsn);
		return false;
	}
	bool retune = m->state != CP_CAMPED || (uint8_t)ci != m->on_chan;
	m->state = CP_CAMPED;
	m->rest_lsn = lsn;
	m->heard_ms = now;
	m->no_system = false;
	m->other = CP_OTHER_NONE;
	m->probe = false;
	m->pend_lsn = 0;
	if (retune) {
		tune(m, now, (uint8_t)ci, 0);
	}
	return true;
}

static bool follow(cp_ms_t *m, uint32_t now, uint8_t lsn, bool group, uint32_t dst)
{
	int ci = chan_on(m, m->site, lsn);
	if (ci < 0) {
		unmapped(m, lsn);
		return false;
	}
	m->state = CP_FOLLOW;
	memset(&m->call, 0, sizeof(m->call));
	m->call.group = group;
	m->call.dst = dst;
	m->call.lsn = lsn;
	m->call.start_ms = now;
	m->active_ms = now;
	m->st.followed++;
	tune(m, now, (uint8_t)ci, cp_lsn_slot(lsn));
	return true;
}

// Back from a call to the last known Rest Channel, confirmed there by the loss timer (4.5)
static void go_rest(cp_ms_t *m, uint32_t now)
{
	if (m->state == CP_FOLLOW) {
		m->st.returns++;
	}
	if (m->rest_lsn == 0 || !camp(m, now, m->rest_lsn)) {
		hunt_start(m, now, false);
	}
}

static void leave_data(cp_ms_t *m, uint32_t now)
{
	m->skip_lsn = m->call.lsn;
	m->skip_dst = (uint16_t)m->call.dst;
	go_rest(m, now);
}

// A Rest Channel named while camped (4.3): the same repeater changes only the slot, which both-slot listening
// already covers; another repeater is a retune. An unmapped one is counted and the radio stays (4.6)
static void rest_named(cp_ms_t *m, uint32_t now, uint8_t lsn)
{
	if (lsn == 0 || lsn == m->rest_lsn) {
		return;
	}
	int ci = chan_on(m, m->site, lsn);
	if (ci < 0) {
		unmapped(m, lsn);
		return;
	}
	m->st.rest_moves++;
	camp(m, now, lsn);
}

static void camped_status(cp_ms_t *m, uint32_t now, const cp_status_t *s)
{
	pick_t p = pick(m, s, 0);
	if (p.lsn != 0) {
		uint8_t rest = s->rest_lsn ? s->rest_lsn : m->rest_lsn;
		if (chan_on(m, m->site, p.lsn) >= 0) {
			m->rest_lsn = rest;
			follow(m, now, p.lsn, p.group, p.dst);
			return;
		}
		unmapped(m, p.lsn);
	}
	rest_named(m, now, s->rest_lsn);
}

// A Rest Channel found while hunting: camp unless (LCP) the candidate's site still has to show its number
static void hunt_found(cp_ms_t *m, uint32_t now, uint8_t lsn, const cp_status_t *s)
{
	if (lsn == 0) {
		return;
	}
	uint8_t site = cur(m)->site;
	if (lcp(m) && site != m->site) {
		if (m->site_ok != site) {
			// Another site is taken only on its own site number (5.2): wait on its Rest Channel for it
			int ci = chan_on(m, site, lsn);
			if (ci < 0) {
				unmapped(m, lsn);
				return;
			}
			m->pend_lsn = lsn;
			if (!m->probe || (uint8_t)ci != m->on_chan) {
				tune(m, now, (uint8_t)ci, 0);
				m->probe = true;
				m->dwell_ms = CP_SITE_ID_MS;
			}
			return;
		}
		m->site = site;
		memset(&m->nbr, 0, sizeof(m->nbr));
	}
	if (chan_on(m, m->site, lsn) < 0) {
		// Nowhere to camp: counted, and the hunt goes on (4.6)
		unmapped(m, lsn);
		return;
	}
	camp(m, now, lsn);
	if (s != NULL) {
		camped_status(m, now, s);
	}
}

// LCP, while hunting: a site number heard on the candidate (neighbor CSBK or short LC)
static bool hunt_site(cp_ms_t *m, uint32_t now, uint8_t site)
{
	if (!lcp(m) || site == 0) {
		return true;
	}
	if (site != cur(m)->site) {
		// Not the site this repeater is programmed for: not this system's repeater as programmed
		hunt_next(m, now);
		return false;
	}
	m->site_ok = site;
	if (m->pend_lsn != 0) {
		uint8_t lsn = m->pend_lsn;
		m->pend_lsn = 0;
		hunt_found(m, now, lsn, NULL);
		return false;
	}
	return true;
}

static void other_sys(cp_ms_t *m, uint32_t now, cp_other_t kind)
{
	m->other = kind;
	m->other_ms = now;
	// Another system on this frequency: not a Cap+ repeater, so the hunt moves on (section 2)
	if (m->state == CP_HUNT) {
		hunt_next(m, now);
	}
}

// --- Input ---

void cp_ms_start(cp_ms_t *m, const cp_cfg_t *cfg, uint32_t now_ms)
{
	memset(m, 0, sizeof(*m));
	m->cfg = cfg;
	if (cfg->opts & CP_OPT_LCP) {
		m->site = cfg->home_site;
		if (m->site == 0 && cfg->nchans > 0) {
			m->site = cfg->chans[0].site;
		}
	}
	hunt_start(m, now_ms, false);
}

void cp_ms_stop(cp_ms_t *m)
{
	m->state = CP_OFF;
	m->nact = 0;
}

// Bursts with another color code than the repeater's are ignored and counted (4.2)
static bool cc_ok(cp_ms_t *m, uint8_t cc)
{
	if (m->state == CP_OFF || m->cfg == NULL || m->cfg->nchans == 0) {
		return false;
	}
	if (cc != cur(m)->cc) {
		m->st.foreign_cc++;
		return false;
	}
	return true;
}

static void status_in(cp_ms_t *m, uint32_t now, const uint8_t d[CP_CSBK_BYTES], bool good)
{
	cp_status_t s;
	bool partial;
	bool whole = cp_reasm_feed(&m->reasm, d, &s, &partial);
	m->st.frag_dropped = m->reasm.dropped;
	if (!whole && !partial) {
		return;
	}
	m->st.status += whole;
	m->round_heard = true;
	// Section 2: one good System Status confirms Cap+; one taken with a bad CRC doesn't
	m->confirmed |= good;
	m->status_ms = now;
	m->status_lsn = s.rest_lsn;
	uint8_t on = (uint8_t)(((d[2] >> 5) & 1u) + 1u);
	switch (m->state) {
	case CP_HUNT:
		hunt_found(m, now, s.rest_lsn, &s);
		break;
	case CP_CAMPED:
		m->heard_ms = now;
		camped_status(m, now, &s);
		break;
	case CP_FOLLOW:
		if (on == m->on_slot) {
			// The repeater broadcasts the status on the call's slot once the hang time is over: the call ended (4.5),
			// unless this status still lists it there (then the call goes on)
			uint8_t i = (uint8_t)(m->call.lsn - 1u);
			bool listed = m->call.lsn >= 1 && m->call.lsn <= CP_LSN_MAP &&
				      (m->call.group ? ((s.group_map >> i) & 1u) && s.tg[i] == m->call.dst
						     : ((s.indiv_map >> i) & 1u) && s.indiv_id[i] == m->call.dst);
			if (listed) {
				m->active_ms = now;
				break;
			}
			if (s.rest_lsn != 0) {
				m->rest_lsn = s.rest_lsn;
			}
			pick_t p = pick(m, &s, m->call.lsn);
			if (p.lsn == 0 || !follow(m, now, p.lsn, p.group, p.dst)) {
				go_rest(m, now);
			}
		} else {
			// Another call's slot: only the Rest Channel is taken, and an All Call preempts the call (4.4, 4.5)
			if (s.rest_lsn != 0) {
				m->rest_lsn = s.rest_lsn;
			}
			pick_t p = pick(m, &s, m->call.lsn);
			if (p.rank == 3 && !(m->call.group && m->call.dst == CP_ALL_CALL)) {
				follow(m, now, p.lsn, p.group, p.dst);
			}
		}
		break;
	default:
		break;
	}
}

static void neighbor_in(cp_ms_t *m, uint32_t now, const uint8_t d[CP_CSBK_BYTES], bool good)
{
	cp_neighbor_t nb;
	if (!cp_neighbor_parse(d, &nb)) {
		return;
	}
	m->round_heard = true;
	m->confirmed |= good;
	if (m->state == CP_HUNT) {
		if (lcp(m)) {
			if (nb.site != cur(m)->site) {
				hunt_next(m, now);	// not the site this repeater is programmed for (5.2)
				return;
			}
			// The site number matched: this site becomes the one in use
			m->site_ok = nb.site;
			m->site = nb.site;
		}
		m->nbr = nb;
		m->pend_lsn = 0;
		hunt_found(m, now, nb.rest_lsn, NULL);
		return;
	}
	if (lcp(m) && nb.site != m->site) {
		return;	// a repeater of another site, programmed here by mistake: not taken
	}
	m->nbr = nb;
	if (m->state == CP_CAMPED) {
		m->heard_ms = now;
		rest_named(m, now, nb.rest_lsn);
	} else if (nb.rest_lsn != 0) {
		m->rest_lsn = nb.rest_lsn;
	}
}

void cp_ms_csbk(cp_ms_t *m, uint32_t now_ms, uint8_t slot, uint8_t cc, const uint8_t csbk[CP_CSBK_BYTES], bool crc_ok)
{
	if (!cc_ok(m, cc)) {
		return;
	}
	if (!crc_ok) {
		// Restricted access (3.1): taken only when the same 12 octets failed among the last few failures
		if (!((m->cfg->opts & CP_OPT_ACCEPT_BAD_CRC) && rx_seen(&m->seen, csbk, CP_CSBK_BYTES))) {
			m->st.crc_bad++;
			cp_reasm_bad(&m->reasm, slot);
			m->st.frag_dropped = m->reasm.dropped;
			return;
		}
		m->st.crc_taken++;
	}
	uint8_t op = csbk[0] & 0x3Fu;
	uint8_t fid = csbk[1];
	if (fid == 0x00u && op == 0x19u) {
		other_sys(m, now_ms, CP_OTHER_TIER3);	// C_ALOHA
		return;
	}
	if (fid == 0x06u) {
		other_sys(m, now_ms, CP_OTHER_CONNECT_PLUS);
		return;
	}
	if (fid != CP_FID) {
		return;
	}
	m->st.csbk += crc_ok;
	if (m->state == CP_FOLLOW && slot == m->on_slot) {
		m->active_ms = now_ms;
	}
	switch (op) {
	case 0x19u:
		// The Capacity Max Aloha opcode (6.4). Other unlisted FID 0x10 opcodes are only counted: Cap+ may use more
		// opcodes than the spec lists, so they don't make the repeater another system
		other_sys(m, now_ms, CP_OTHER_CAPMAX);
		return;
	case CP_OP_STATUS:
		status_in(m, now_ms, csbk, crc_ok);
		return;
	case CP_OP_NEIGHBOR:
		neighbor_in(m, now_ms, csbk, crc_ok);
		return;
	case CP_OP_PREAMBLE: {
		cp_preamble_t p;
		cp_preamble_parse(csbk, &p);
		m->round_heard = true;
		if (m->state == CP_CAMPED) {
			// A data call took the Rest Channel's slot: the next status or short LC names the new one (4.3). The
			// preamble's own LSN (one decoder, 3.5) isn't used to move
			m->heard_ms = now_ms;
		} else if (m->state == CP_FOLLOW && slot == m->on_slot && p.data && !m->call.group && !m->call.voice) {
			leave_data(m, now_ms);	// individual data, not voice (4.4)
		}
		return;
	}
	case CP_OP_CALL_ALERT:
	case CP_OP_CALL_ALERT_ACK:
	case CP_OP_REVERT_ANNOUNCE:
	case CP_OP_REVERT_GRANT:
	case CP_OP_UNKNOWN_3A:
	case CP_OP_UNKNOWN_3C:
		// Known Cap+ PDUs a voice follower has no use for (3.7): they keep the Rest Channel alive, nothing more
		m->st.unknown++;
		m->round_heard = true;
		if (m->state == CP_CAMPED) {
			m->heard_ms = now_ms;
		}
		return;
	default:
		m->st.unknown++;
		return;
	}
}

void cp_ms_slc(cp_ms_t *m, uint32_t now_ms, uint32_t slc)
{
	if (m->state == CP_OFF || m->cfg == NULL || m->cfg->nchans == 0) {
		return;
	}
	uint8_t lsn, site;
	if (!cp_slc_parse(slc, &lsn, &site)) {
		switch ((slc >> 24) & 0x0Fu) {
		case 2: case 3:
			other_sys(m, now_ms, CP_OTHER_TIER3);	// C_SYS_Parms, P_SYS_Parms
			break;
		case 9: case 10:
			other_sys(m, now_ms, CP_OTHER_CONNECT_PLUS);
			break;
		case 14:
			other_sys(m, now_ms, CP_OTHER_CAPMAX);
			break;
		default:
			break;
		}
		return;
	}
	m->st.slc++;
	if (lsn == 0) {
		return;
	}
	if (m->state == CP_HUNT) {
		if (!hunt_site(m, now_ms, site) || m->state != CP_HUNT) {
			return;
		}
		m->round_heard = true;
		// A short LC alone never confirms Cap+ (section 2): Capacity Max sends the same octets. Go to the repeater it
		// names and wait there for a status, once per candidate
		if (m->probe) {
			return;
		}
		uint8_t s = lcp(m) ? cur(m)->site : m->site;
		int ci = chan_on(m, s, lsn);
		if (ci < 0) {
			unmapped(m, lsn);
			return;
		}
		if ((uint8_t)ci != m->on_chan) {
			tune(m, now_ms, (uint8_t)ci, 0);
		}
		m->probe = true;
		m->dwell_ms = loss_ms(m);
		m->tuned_ms = now_ms;
		return;
	}
	if (lcp(m) && site != 0 && site != m->site) {
		return;
	}
	// A short LC lags the System Status (3.4): a recent status naming another LSN wins
	if (m->status_lsn != 0 && m->status_lsn != lsn && now_ms - m->status_ms < CP_SLC_LAG_MS) {
		return;
	}
	if (m->state == CP_CAMPED) {
		m->heard_ms = now_ms;
		if (m->confirmed) {
			rest_named(m, now_ms, lsn);
		}
	} else if (m->state == CP_FOLLOW) {
		m->rest_lsn = lsn;
	}
}

void cp_ms_lc(cp_ms_t *m, uint32_t now_ms, uint8_t slot, uint8_t cc, const uint8_t lc[9], bool terminator)
{
	if (!cc_ok(m, cc)) {
		return;
	}
	cp_lc_t l;
	if (!cp_lc_parse(lc, &l)) {
		return;
	}
	bool wanted = cp_ms_wants(m, l.group, l.dst, l.emergency);
	switch (m->state) {
	case CP_HUNT:
		m->sync_seen = true;
		if (l.rest_lsn == 0 || terminator) {
			return;
		}
		// A set-up header names the new Rest Channel (4.2 step 1); the call itself is on this slot
		m->round_heard = true;
		if (wanted && (slot == 1 || slot == 2) && !(lcp(m) && cur(m)->site != m->site && m->site_ok != cur(m)->site)) {
			if (lcp(m)) {
				m->site = cur(m)->site;
			}
			m->rest_lsn = l.rest_lsn;
			if (follow(m, now_ms, cp_lsn(cur(m)->num, slot), l.group, l.dst)) {
				m->call.src = l.src;
				m->call.voice = true;
				m->call.emergency = l.emergency;
				m->call.privacy = l.privacy;
			}
			return;
		}
		hunt_found(m, now_ms, l.rest_lsn, NULL);
		return;
	case CP_CAMPED:
		m->heard_ms = now_ms;
		if (terminator || m->rest_lsn == 0 || slot != cp_lsn_slot(m->rest_lsn) ||
		    cur(m)->num != cp_lsn_rpt(m->rest_lsn)) {
			return;
		}
		// A call on the Rest Channel's slot: the slot became its traffic channel (4.3)
		if (wanted) {
			uint8_t lsn = m->rest_lsn;
			if (l.rest_lsn != 0) {
				m->rest_lsn = l.rest_lsn;
			}
			if (follow(m, now_ms, lsn, l.group, l.dst)) {
				m->call.src = l.src;
				m->call.voice = true;
				m->call.emergency = l.emergency;
				m->call.privacy = l.privacy;
			}
			return;
		}
		// Not of interest: the header's new Rest Channel, else the next status or short LC
		rest_named(m, now_ms, l.rest_lsn);
		return;
	case CP_FOLLOW:
		if (slot != m->on_slot) {
			return;
		}
		m->active_ms = now_ms;
		if (l.rest_lsn != 0) {
			m->rest_lsn = l.rest_lsn;
		}
		if (l.group == m->call.group && l.dst == m->call.dst) {
			// The same call, perhaps a new talker (4.5)
			if (l.src != 0) {
				m->call.src = l.src;
			}
			m->call.voice = true;
			m->call.emergency = l.emergency;
			m->call.privacy = l.privacy;
			return;
		}
		// Another call on this slot (a zero hang time puts each over anywhere, 4.5)
		if (wanted) {
			m->call.group = l.group;
			m->call.dst = l.dst;
			m->call.src = l.src;
			m->call.voice = true;
			m->call.emergency = l.emergency;
			m->call.privacy = l.privacy;
			m->call.start_ms = now_ms;
			m->st.followed++;
		} else if (!terminator) {
			go_rest(m, now_ms);
		}
		return;
	default:
		return;
	}
}

void cp_ms_burst(cp_ms_t *m, uint32_t now_ms, uint8_t slot, uint8_t cc, cp_burst_t kind)
{
	if (!cc_ok(m, cc)) {
		return;
	}
	if (m->state == CP_HUNT) {
		m->sync_seen = true;
		return;
	}
	if (m->state != CP_FOLLOW || slot != m->on_slot) {
		return;
	}
	m->active_ms = now_ms;
	if (kind == CP_BURST_DATA && !m->call.group && !m->call.voice) {
		leave_data(m, now_ms);	// an individual entry that turned out to be data (4.4)
	}
}

bool cp_ms_poll(cp_ms_t *m, uint32_t now_ms, cp_act_t *out)
{
	if (m->state == CP_OFF || m->cfg == NULL) {
		return false;
	}
	if (m->other != CP_OTHER_NONE && now_ms - m->other_ms >= CP_OTHER_MS) {
		m->other = CP_OTHER_NONE;
	}
	uint32_t dt = now_ms - m->tuned_ms;
	switch (m->state) {
	case CP_HUNT:
		if (m->hn == 0) {
			break;
		}
		if (m->probe) {
			if (dt >= m->dwell_ms) {
				hunt_next(m, now_ms);
			}
		} else if (m->hunt_idle) {
			// The idle pass: one beacon interval at least on each candidate (4.1 idle dwell)
			if (dt >= loss_ms(m)) {
				hunt_next(m, now_ms);
			}
		} else if (dt >= (m->sync_seen ? CP_HUNT_KEYED_MS : CP_HUNT_QUIET_MS)) {
			hunt_next(m, now_ms);
		}
		break;
	case CP_CAMPED:
		if (now_ms - m->heard_ms >= loss_ms(m)) {
			hunt_start(m, now_ms, true);
		}
		break;
	case CP_FOLLOW:
		if (now_ms - m->active_ms >= CP_INACTIVE_MS) {
			go_rest(m, now_ms);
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
