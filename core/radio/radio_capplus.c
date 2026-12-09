// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The radio core's MOTOTRBO trunked side (radio_capplus.h): the system of the channel selected, the engine of its
// kind running on it (Capacity Plus, docs/spec/capacity-plus.md 4, or Connect Plus, connect-plus.md 4), and what the
// DMR stack hears fed to it: every burst through the RX tap, the CACH short LCs at each tick. Both engines have one
// driver shape (trbo.h): the eng_* calls below pick one, everything else is shared. radio_sm.c tunes where the engine
// says and configures the stack. Receive only: nothing here keys the transmitter, and the tap never takes a call's
// burst from the stack
#include <string.h>
#include "radio/radio_capplus.h"
#if CONFIG_DMR_CAPPLUS
#include "codeplug/codeplug_kv.h"
#include "codeplug/codeplug_tag.h"	// CODEPLUG_SYSTEM_NONE
#include "dmr/call/dmr_call.h"
#include "dmr/call/dmr_lc.h"

// The engine and its system in plain RAM, as the Tier III ones (radio_sm_t may sit in a CPU-only RAM that is full).
// One engine runs at a time: the system's kind says which
static union {
	cp_ms_t cp;
	cnp_ms_t cnp;
} eng;
static radio_cp_setup_t cps;
static bool on;
static uint8_t sys_shown;	// the channel's system, n + 1 (0: not a Capacity Plus channel)
static bool unavail;
static bool monitor_own;	// the system's own CP_OPT_MONITOR; digital monitor adds it while on
static uint8_t kv_serial;	// codeplug_kv_serial() when cps was loaded
static uint32_t slc_seen;	// the stack's short LC count already given to the engine
static uint32_t unmapped_seen, unmapped_ms;	// the engine's unmapped count last seen, and when it moved
static bool unmapped_on;		// ... less than RADIO_CP_UNMAPPED_MS ago

static struct {
	uint32_t tunes, taps, taken, slc_fed;
} cnt;

// The debug link's copy: written by the radio task between two increments of seq, read by any task (radio_cp_view)
static struct {
	volatile uint8_t seq;
	radio_cp_view_t v;
} dview;

static trbo_burst_t burst_kind(uint8_t kind)
{
	switch (kind) {
	case DMR_BURST_VOICE:
		return TRBO_BURST_VOICE;
	case DMR_BURST_DATA_HEADER:
	case DMR_BURST_RATE_12_DATA:
	case DMR_BURST_RATE_34_DATA:
	case DMR_BURST_RATE_1_DATA:
	case DMR_BURST_USBD:
		return TRBO_BURST_DATA;
	case DMR_BURST_IDLE:
		return TRBO_BURST_IDLE;
	default:
		return TRBO_BURST_OTHER;
	}
}

// --- The engine of the system's kind: the only place that tells them apart ---

static bool is_cnp(void)
{
	return cps.kind == RADIO_CP_KIND_CNP;
}

static void eng_start(uint32_t now_ms)
{
	if (is_cnp()) {
		cnp_ms_start(&eng.cnp, &cps.cnp, now_ms);
	} else {
		cp_ms_start(&eng.cp, &cps.cfg, now_ms);
	}
}

static void eng_stop(void)
{
	if (is_cnp()) {
		cnp_ms_stop(&eng.cnp);
	} else {
		cp_ms_stop(&eng.cp);
	}
}

static void eng_burst(uint32_t now_ms, uint8_t slot, uint8_t cc, trbo_burst_t kind)
{
	if (is_cnp()) {
		cnp_ms_burst(&eng.cnp, now_ms, slot, cc, kind);
	} else {
		cp_ms_burst(&eng.cp, now_ms, slot, cc, kind);
	}
}

// A CSBK to the engine. True when it is the system's own (its FID): the stack never sees those
static bool eng_csbk(uint32_t now_ms, uint8_t slot, uint8_t cc, const uint8_t *d, bool crc_ok)
{
	if (is_cnp()) {
		cnp_ms_csbk(&eng.cnp, now_ms, slot, cc, d, crc_ok);
		return d[1] == CNP_FID;
	}
	cp_ms_csbk(&eng.cp, now_ms, slot, cc, d, crc_ok);
	return d[1] == CP_FID;
}

static void eng_lc(uint32_t now_ms, uint8_t slot, uint8_t cc, const uint8_t lc[DMR_LC_BYTES], bool terminator)
{
	if (is_cnp()) {
		cnp_ms_lc(&eng.cnp, now_ms, slot, cc, lc, terminator);
	} else {
		cp_ms_lc(&eng.cp, now_ms, slot, cc, lc, terminator);
	}
}

static void eng_slc(uint32_t now_ms, uint32_t slc)
{
	if (is_cnp()) {
		cnp_ms_slc(&eng.cnp, now_ms, slc);
	} else {
		cp_ms_slc(&eng.cp, now_ms, slc);
	}
}

static bool eng_poll(uint32_t now_ms, trbo_act_t *out)
{
	return is_cnp() ? cnp_ms_poll(&eng.cnp, now_ms, out) : cp_ms_poll(&eng.cp, now_ms, out);
}

static trbo_state_t eng_state(void)
{
	return is_cnp() ? eng.cnp.state : eng.cp.state;
}

// The programmed repeaters and the one listened to
static const trbo_chan_t *eng_chans(uint8_t *n)
{
	*n = is_cnp() ? cps.cnp.nchans : cps.cfg.nchans;
	return is_cnp() ? cps.cnp.chans : cps.cfg.chans;
}

static uint8_t eng_on_chan(void)
{
	return is_cnp() ? eng.cnp.on_chan : eng.cp.on_chan;
}

static uint8_t eng_on_slot(void)
{
	return is_cnp() ? eng.cnp.on_slot : eng.cp.on_slot;
}

// A header's or terminator's LC from the burst's own info bits, as the stack takes it (the modem's LC buffer may still
// hold the last call's), else the modem's checked LC
static bool burst_lc(const dmr_burst_t *b, uint8_t mask, uint8_t lc[DMR_LC_BYTES])
{
	if (b->len >= DMR_LC_FULL_BYTES) {
		return dmr_lc_decode_full(b->payload, mask, lc) >= 0;
	}
	if (b->lc_valid && b->crc_ok) {
		memcpy(lc, b->lc, DMR_LC_BYTES);
		return true;
	}
	return false;
}

// The RX tap (both slots, after the color code filter): every burst to the engine. Only the system's own CSBKs (FID
// 0x10 on Capacity Plus, 0x06 on Connect Plus) are taken from the stack: they are neither calls nor data. Voice, LCs
// and everything else go on to it
static bool cp_tap(const dmr_burst_t *b, uint32_t now_ms, void *ctx)
{
	(void)ctx;
	if (!on) {
		return false;
	}
	cnt.taps++;
	uint8_t slot = (b->ts == 1 || b->ts == 2) ? (uint8_t)b->ts : 0u;
	eng_burst(now_ms, slot, b->cc, burst_kind(b->kind));
	uint8_t lc[DMR_LC_BYTES];
	switch (b->kind) {
	case DMR_BURST_CSBK:
		if (b->len < CP_CSBK_BYTES) {
			return false;
		}
		if (eng_csbk(now_ms, slot, b->cc, b->payload, b->crc_ok)) {
			cnt.taken++;
			return true;
		}
		return false;
	case DMR_BURST_VOICE_LC_HEADER:
		if (burst_lc(b, DMR_RS_MASK_VOICE_HEADER, lc)) {
			eng_lc(now_ms, slot, b->cc, lc, false);
		}
		return false;
	case DMR_BURST_TERMINATOR_LC:
		if (burst_lc(b, DMR_RS_MASK_TERMINATOR, lc)) {
			eng_lc(now_ms, slot, b->cc, lc, true);
		}
		return false;
	case DMR_BURST_VOICE:
		if (b->lc_valid) {
			eng_lc(now_ms, slot, b->cc, b->lc, false);	// the embedded LC, at burst F
		}
		return false;
	default:
		return false;
	}
}

static uint16_t *opts(void)
{
	return is_cnp() ? &cps.cnp.opts : &cps.cfg.opts;
}

// CP_OPT_MONITOR and CNP_OPT_MONITOR are one bit
_Static_assert(CP_OPT_MONITOR == CNP_OPT_MONITOR, "one monitor bit");
static void set_monitor(bool hear_all)
{
	if (monitor_own || hear_all) {
		*opts() |= CP_OPT_MONITOR;
	} else {
		*opts() &= (uint16_t)~CP_OPT_MONITOR;
	}
}

bool radio_cp_select(const channel_t *ch)
{
	radio_cp_leave();
	// (a channel that names no system still shows as one of the kind)
	sys_shown = (uint8_t)(ch->system < CODEPLUG_SYSTEM_NONE ? ch->system + 1u : CODEPLUG_SYSTEM_NONE);
	unavail = !radio_cp_load(ch->system, &cps);
	if (unavail) {
		return false;
	}
	kv_serial = codeplug_kv_serial();
	monitor_own = (*opts() & CP_OPT_MONITOR) != 0;
	if (ch->accept_bad_crc && !is_cnp()) {
		cps.cfg.opts |= CP_OPT_ACCEPT_BAD_CRC;	// for this channel only, as on a Tier III one
	}
	radio_cp_talk(ch, &cps);
	return true;
}

bool radio_cp_same(const channel_t *ch)
{
	if (!on || ch->system != cps.sys || kv_serial != codeplug_kv_serial()) {
		return false;
	}
	radio_cp_talk(ch, &cps);	// the engine reads cfg in place: the new talkgroups count from the next PDU
	return true;
}

void radio_cp_begin(uint32_t now_ms, bool hear_all)
{
	if (unavail || sys_shown == 0) {
		return;
	}
	if (on) {
		eng_stop();
	}
	set_monitor(hear_all);
	memset(&cnt, 0, sizeof cnt);
	unmapped_seen = 0;
	unmapped_on = false;
	slc_seen = dmr_call_short_lc(&(uint32_t){ 0 }, &(uint32_t){ 0 });	// only short LCs from now on
	eng_start(now_ms);
	on = true;
	dmr_call_set_rx_tap(cp_tap, NULL);
}

void radio_cp_leave(void)
{
	if (!on) {
		return;
	}
	eng_stop();
	on = false;
	dmr_call_set_rx_tap(NULL, NULL);
}

void radio_cp_off(void)
{
	radio_cp_leave();
	sys_shown = 0;
	unavail = false;
}

bool radio_cp_on(void)
{
	return on;
}

void radio_cp_monitor(bool hear_all)
{
	if (on) {
		set_monitor(hear_all);
	}
}

bool radio_cp_poll(uint32_t now_ms, trbo_act_t *out)
{
	if (!on) {
		return false;
	}
	// The CACH short LC: the latest one is enough, as for Tier III (one comes every 4 bursts; the Capacity Plus engine
	// reads one Rest Channel number from each, the Connect Plus one counts words in a row)
	uint32_t slc, bad;
	uint32_t n = dmr_call_short_lc(&slc, &bad);
	if (n != slc_seen) {
		slc_seen = n;
		cnt.slc_fed++;
		eng_slc(now_ms, slc);
	}
	return eng_poll(now_ms, out);
}

void radio_cp_drive(radio_cp_drive_t *d)
{
	memset(d, 0, sizeof *d);
	d->state = on ? eng_state() : TRBO_OFF;
	d->on_slot = eng_on_slot();
	if (is_cnp()) {
		d->own_id = cps.cnp.own_id;
		d->call_group = eng.cnp.call.group;
		d->call_dst = eng.cnp.call.dst;
		d->call_src = eng.cnp.call.src;
	} else {
		d->own_id = cps.cfg.own_id;
		d->call_group = eng.cp.call.group;
		d->call_dst = eng.cp.call.dst;
		d->call_src = eng.cp.call.src;
	}
}

uint8_t radio_cp_ts(uint8_t slot)
{
	if (slot == 1 || slot == 2) {
		return slot;
	}
	uint8_t n;
	const trbo_chan_t *c = eng_chans(&n);
	if (!is_cnp() && eng.cp.rest_lsn != 0 && eng.cp.on_chan < n && c[eng.cp.on_chan].num == cp_lsn_rpt(eng.cp.rest_lsn)) {
		return cp_lsn_slot(eng.cp.rest_lsn);
	}
	return 1;
}

void radio_cp_tuned(void)
{
	cnt.tunes++;
}

void radio_cp_brief(uint32_t now_ms, radio_cp_brief_t *b)
{
	memset(b, 0, sizeof *b);
	b->sys = sys_shown;
	b->unavail = unavail;
	b->on = on;
	b->kind = unavail ? 0u : cps.kind;
	bool cnp = is_cnp();
	if (on) {
		uint32_t un = cnp ? eng.cnp.st.unmapped : eng.cp.st.unmapped;
		if (un != unmapped_seen) {
			unmapped_seen = un;
			unmapped_ms = now_ms;
			unmapped_on = true;
		}
		if (unmapped_on && now_ms - unmapped_ms >= RADIO_CP_UNMAPPED_MS) {
			unmapped_on = false;
		}
		trbo_state_t st = eng_state();
		b->state = (uint8_t)st;
		b->no_system = st == TRBO_HUNT && (cnp ? eng.cnp.no_system : eng.cp.no_system);
		b->other = st == TRBO_HUNT ? (uint8_t)(cnp ? eng.cnp.other : eng.cp.other) : (uint8_t)TRBO_OTHER_NONE;
		b->other_net = b->other == TRBO_OTHER_NETWORK ? eng.cnp.other_net : 0u;
		b->unmapped = unmapped_on ? (cnp ? eng.cnp.unmapped_lcn : eng.cp.unmapped_rpt) : 0u;
		b->rest_lsn = cnp ? 0u : eng.cp.rest_lsn;
		if (st == TRBO_FOLLOW) {
			radio_cp_drive_t d;
			radio_cp_drive(&d);
			b->call_group = d.call_group;
			b->call_dst = d.call_dst;
			b->call_src = d.call_src;
		}
	}
	// The debug link's copy, with the rest of the engine's state
	radio_cp_view_t *v = &dview.v;
	dview.seq++;
	__atomic_signal_fence(__ATOMIC_SEQ_CST);
	memset(v, 0, sizeof *v);
	v->b = *b;
	uint8_t n;
	const trbo_chan_t *chans = eng_chans(&n);
	uint8_t at = eng_on_chan();
	const trbo_chan_t *c = on && at < n ? &chans[at] : NULL;
	v->rpt = c != NULL ? c->num : 0u;
	v->slot = eng_on_slot();
	v->cc = c != NULL ? c->cc : 0u;
	v->rx_hz = c != NULL ? c->rx_hz : 0u;
	v->nchans = n;
	if (cnp) {
		v->site = eng.cnp.site;
		v->confirmed = eng.cnp.confirmed;
		v->own_id = cps.cnp.own_id;
		v->loss_ms = cps.cnp.loss_ms != 0 ? cps.cnp.loss_ms : (uint16_t)CNP_LOSS_MS;
		v->unmapped_rpt = eng.cnp.unmapped_lcn;
		v->call.group = eng.cnp.call.group;
		v->call.dst = eng.cnp.call.dst;
		v->call.src = eng.cnp.call.src;
		v->call.voice = eng.cnp.call.voice;
		v->call.emergency = eng.cnp.call.emergency;
		v->call.privacy = eng.cnp.call.privacy;
		v->call.start_ms = eng.cnp.call.start_ms;
		// The counters both engines have, then Connect Plus's own
		v->st.csbk = eng.cnp.st.csbk;
		v->st.crc_bad = eng.cnp.st.crc_bad;
		v->st.slc = eng.cnp.st.slc;
		v->st.unknown = eng.cnp.st.unknown;
		v->st.followed = eng.cnp.st.followed;
		v->st.returns = eng.cnp.st.returns;
		v->st.hunts = eng.cnp.st.hunts;
		v->st.unmapped = eng.cnp.st.unmapped;
		v->st.foreign_cc = eng.cnp.st.foreign_cc;
		v->network = cps.cnp.network;
		v->ctl_lcn = on && eng.cnp.ctl_chan < n ? chans[eng.cnp.ctl_chan].num : 0u;
		v->ctl_slot = eng.cnp.ctl_slot;
		v->grant = eng.cnp.grant;
		v->other_net = eng.cnp.other_net;
		v->grants = eng.cnp.st.grants;
		v->data = eng.cnp.st.data;
		v->releases = eng.cnp.st.releases;
		v->held = eng.cnp.st.held;
		v->wrong_rpt = eng.cnp.st.wrong_rpt;
	} else {
		v->site = eng.cp.site;
		v->confirmed = eng.cp.confirmed;
		v->own_id = cps.cfg.own_id;
		v->loss_ms = cps.cfg.loss_ms != 0 ? cps.cfg.loss_ms : (uint16_t)CP_LOSS_MS;
		v->unmapped_rpt = eng.cp.unmapped_rpt;
		v->call = eng.cp.call;
		v->st = eng.cp.st;
	}
	v->tunes = cnt.tunes;
	v->taps = cnt.taps;
	v->taken = cnt.taken;
	v->slc_fed = cnt.slc_fed;
	__atomic_signal_fence(__ATOMIC_SEQ_CST);
	dview.seq++;
}

void radio_cp_view(radio_cp_view_t *out)
{
	uint8_t seq;
	do {
		seq = dview.seq;
		__atomic_signal_fence(__ATOMIC_SEQ_CST);
		*out = dview.v;
		__atomic_signal_fence(__ATOMIC_SEQ_CST);
	} while ((seq & 1u) || seq != dview.seq);
}
#endif
