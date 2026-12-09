// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The capplus section: a MOTOTRBO trunked channel's engine (Capacity Plus, docs/spec/capacity-plus.md 4, or Connect
// Plus, connect-plus.md 4; core/radio/radio_capplus.h) as the radio task last saw it: the system kind, the Rest Channel
// or control channel, the repeater and slot listened to, the call followed, the last Connect Plus grant and the
// engine's counters. "cp.built=0" without CONFIG_DMR_CAPPLUS
#include "config.h"
#include "debuglink/debuglink.h"
#if CONFIG_DMR_CAPPLUS
#include "radio/radio_capplus.h"
#endif

// noinline: its copy of the engine's view would otherwise sit in the section dispatcher's frame, under every section
__attribute__((noinline)) void debuglink_view_capplus(dl_text_t *t)
{
#if CONFIG_DMR_CAPPLUS
	static const char *const states[] = { "off", "hunt", "camped", "follow" };
	static const char *const others[] = { "none", "tier3", "connect_plus", "capmax", "capplus", "network" };
	static const char *const kinds[] = { "capplus", "lcp", "connect_plus" };
	radio_cp_view_t x;
	const cp_stats_t *s = &x.st;

	radio_cp_view(&x);
	// on=0: no channel of the kind runs, the rest then the last one's. sys: the codeplug system n + 1, 0 none
	// kind: the system kind (cp.lcp before Connect Plus came)
	dl_text(t, "cp.built=1\ncp.on=%u\ncp.sys=%u\ncp.unavail=%u\ncp.kind=%s\ncp.state=%s\ncp.site=%u\n", x.b.on,
		x.b.sys, x.b.unavail, x.b.kind < 3u ? kinds[x.b.kind] : "?", x.b.state < 4u ? states[x.b.state] : "?", x.site);
	dl_text(t, "cp.rest_lsn=%u\ncp.rpt=%u\ncp.slot=%u\ncp.cc=%u\ncp.rx_hz=%u\ncp.confirmed=%u\ncp.no_system=%u\n",
		x.b.rest_lsn, x.rpt, x.slot, x.cc, (unsigned)x.rx_hz, x.confirmed, x.b.no_system);
	dl_text(t, "cp.other=%s\ncp.unmapped=%u\ncp.unmapped_rpt=%u\ncp.nchans=%u\ncp.own_id=%u\ncp.loss_ms=%u\n",
		x.b.other < 6u ? others[x.b.other] : "?", x.b.unmapped, x.unmapped_rpt, x.nchans, (unsigned)x.own_id,
		x.loss_ms);
	// Connect Plus: the Network ID, the control channel as LCN,slot (0 not known), another network heard, the last
	// voice grant as source,destination,LCN,slot,call type
	dl_text(t, "cp.net=%u\ncp.ctl=%u,%u\ncp.other_net=%u\ncp.grant=%u,%u,%u,%u,%u\n", x.network, x.ctl_lcn,
		x.ctl_slot, x.other_net, (unsigned)x.grant.src, (unsigned)x.grant.dst, x.grant.lcn, x.grant.slot,
		x.grant.type);
	// The call followed now, or the last one
	dl_text(t, "cp.call_group=%u\ncp.call_dst=%u\ncp.call_src=%u\ncp.call_lsn=%u\ncp.call_voice=%u\n", x.call.group,
		(unsigned)x.call.dst, (unsigned)x.call.src, x.call.lsn, x.call.voice);
	dl_text(t, "cp.call_emergency=%u\ncp.call_privacy=%u\n", x.call.emergency, x.call.privacy);
	// The engine's counters since it started, then the radio core's
	dl_text(t, "cp.csbk=%u\ncp.crc_bad=%u\ncp.crc_taken=%u\ncp.status=%u\ncp.frag_dropped=%u\ncp.slc=%u\n",
		(unsigned)s->csbk, (unsigned)s->crc_bad, (unsigned)s->crc_taken, (unsigned)s->status,
		(unsigned)s->frag_dropped, (unsigned)s->slc);
	dl_text(t, "cp.unknown=%u\ncp.rest_moves=%u\ncp.followed=%u\ncp.returns=%u\ncp.hunts=%u\ncp.unmapped_n=%u\n",
		(unsigned)s->unknown, (unsigned)s->rest_moves, (unsigned)s->followed, (unsigned)s->returns,
		(unsigned)s->hunts, (unsigned)s->unmapped);
	dl_text(t, "cp.foreign_cc=%u\ncp.grants=%u\ncp.data=%u\ncp.releases=%u\ncp.held=%u\ncp.wrong_rpt=%u\n",
		(unsigned)s->foreign_cc, (unsigned)x.grants, (unsigned)x.data, (unsigned)x.releases, (unsigned)x.held,
		(unsigned)x.wrong_rpt);
	dl_text(t, "cp.tunes=%u\ncp.taps=%u\ncp.taken=%u\ncp.slc_fed=%u\n", (unsigned)x.tunes, (unsigned)x.taps,
		(unsigned)x.taken, (unsigned)x.slc_fed);
#else
	dl_text(t, "cp.built=0\n");
#endif
}
