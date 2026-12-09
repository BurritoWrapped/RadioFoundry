// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The Capacity Plus receive engine (docs/spec/capacity-plus.md 4, 5): hunt for the Rest Channel among the programmed
// repeaters, camp on it, follow the calls of interest to their slot and come back. Receive only: it never transmits.
// The radio core feeds it what the DMR stack hears and polls it for where to listen; it never calls the HAL or an RTOS.
#ifndef RFOUNDRY_CP_MS_H
#define RFOUNDRY_CP_MS_H

#include <stdbool.h>
#include <stdint.h>
#include "dmr/trunk/cp_pdu.h"
#include "dmr/trunk/trbo.h"
#include "fec/rx_seen.h"

#define CP_CHANS_MAX		32u	// programmed repeaters over all sites
#define CP_RPT_MAX		16u	// repeater numbers 1-16 (LSN 1-32)
#define CP_SITES_MAX		15u

// Timers (4.1). The design values are this engine's choices, not observed facts
#define CP_LOSS_MS		5000u	// default Rest Channel loss time
#define CP_HUNT_KEYED_MS	150u	// dwell on a repeater that shows sync
#define CP_HUNT_QUIET_MS	60u	// dwell on a repeater with no sync at all
#define CP_INACTIVE_MS		1000u	// on a traffic slot: nothing heard for this long ends the call
#define CP_OTHER_MS		10000u	// how long another system's kind is shown (cp_ms_t.other)
#define CP_SLC_LAG_MS		240u	// a System Status this recent wins over a short LC that disagrees (3.4, 4.6)
#define CP_SITE_ID_MS		12000u	// LCP: wait this long on another site for its site number (5.1: one roaming
					// beacon every five beacons of about 2 s, plus margin)

// A programmed trunked repeater (1.3): site is the LCP site number 1-15 (0 on a Cap+ system), num the repeater number
// 1-16 (the LSN's repeater)
typedef trbo_chan_t cp_chan_t;
#define CP_CHAN_REVERT		0x01u	// a data revert channel: never camped on or followed (6.1)

// Options
#define CP_OPT_ALLCALL		0x0001u	// follow All Call (talkgroup 255)
#define CP_OPT_PRIVATE		0x0002u	// follow private calls to own_id
#define CP_OPT_MONITOR		0x0004u	// follow every group and private call
#define CP_OPT_EMERGENCY	0x0008u	// follow emergency calls on any talkgroup
#define CP_OPT_ACCEPT_BAD_CRC	0x0010u	// take a CSBK whose CRC failed when the same octets failed before (RAS, 3.1)
#define CP_OPT_LCP		0x0020u	// a Linked Capacity Plus system: sites matter (5)

typedef struct {
	uint16_t own_id;		// 1-65535; 0: private calls are never ours
	uint16_t opts;			// CP_OPT_*
	uint16_t loss_ms;		// 0 = CP_LOSS_MS
	uint8_t home_site;		// LCP: the site to start on (0: the first programmed)
	uint8_t nchans;
	cp_chan_t chans[CP_CHANS_MAX];	// in hunt order within a site
	uint8_t listen[32];		// talkgroups 0-255 listened to, a bitmap: bit (tg & 7) of octet tg >> 3
} cp_cfg_t;

static inline bool cp_cfg_listens(const cp_cfg_t *c, uint8_t tg)
{
	return (c->listen[tg >> 3] >> (tg & 7u)) & 1u;
}
static inline void cp_cfg_listen(cp_cfg_t *c, uint8_t tg, bool on)
{
	if (on) {
		c->listen[tg >> 3] |= (uint8_t)(1u << (tg & 7u));
	} else {
		c->listen[tg >> 3] &= (uint8_t)~(1u << (tg & 7u));
	}
}

// The states, the other systems told apart (2, 6) and the actions: the MOTOTRBO engines' common ones (trbo.h)
typedef trbo_state_t cp_state_t;
#define CP_OFF			TRBO_OFF
#define CP_HUNT			TRBO_HUNT	// looking for the Rest Channel (4.2)
#define CP_CAMPED		TRBO_CAMPED	// on the Rest Channel, both slots (4.3)
#define CP_FOLLOW		TRBO_FOLLOW	// on a call's slot (4.5)
typedef trbo_other_t cp_other_t;
#define CP_OTHER_NONE		TRBO_OTHER_NONE
#define CP_OTHER_TIER3		TRBO_OTHER_TIER3
#define CP_OTHER_CONNECT_PLUS	TRBO_OTHER_CONNECT_PLUS
#define CP_OTHER_CAPMAX		TRBO_OTHER_CAPMAX
typedef trbo_act_t cp_act_t;
#define CP_ACT_NONE		TRBO_ACT_NONE
#define CP_ACT_TUNE		TRBO_ACT_TUNE	// listen to chan, slot (0 both: the Rest Channel)

// The call being followed (FOLLOW), or the last one
typedef struct {
	bool group;
	uint32_t dst;
	uint32_t src;		// from the voice LC, 0 until heard
	uint8_t lsn;
	bool emergency;
	bool privacy;
	bool voice;		// a voice LC was heard (an individual entry may be data, 4.4)
	uint32_t start_ms;
} cp_call_t;

typedef struct {
	uint32_t csbk;		// FID 0x10 CSBKs with a good CRC
	uint32_t crc_bad;	// CSBKs with a bad CRC, dropped
	uint32_t crc_taken;	// ... taken anyway (CP_OPT_ACCEPT_BAD_CRC)
	uint32_t status;	// whole System Status messages
	uint32_t frag_dropped;
	uint32_t slc;		// rest channel short LCs
	uint32_t unknown;	// FID 0x10 CSBKs known but not used (3.7)
	uint32_t rest_moves;	// the Rest Channel moved while camped
	uint32_t followed;
	uint32_t returns;
	uint32_t hunts;
	uint32_t unmapped;	// an LSN whose repeater isn't programmed (4.6); last in cp_ms_t.unmapped_rpt
	uint32_t foreign_cc;	// bursts with another color code than the repeater's
} cp_stats_t;

typedef struct {
	const cp_cfg_t *cfg;
	cp_state_t state;
	uint8_t site;		// the site being used (LCP), 0 on Cap+
	uint8_t rest_lsn;	// the current Rest Channel, 0 = unknown
	uint8_t on_chan;	// index into cfg->chans of the repeater listened to
	uint8_t on_slot;	// 0 both, 1, 2
	uint32_t tuned_ms;	// when the engine last tuned
	uint32_t heard_ms;	// last good Cap+ PDU on the Rest Channel (the loss timer)
	uint32_t active_ms;	// last burst on the followed slot (FOLLOW)
	bool sync_seen;		// any sync since the hunt tuned here
	uint8_t hunt_i;		// the hunt's position
	bool hunt_idle;		// in the idle pass (4.2 step 2)
	bool confirmed;		// a System Status or neighbor CSBK heard since start
	cp_call_t call;
	cp_reasm_t reasm;
	cp_neighbor_t nbr;	// the last neighbor CSBK of this site (LCP)
	uint8_t unmapped_rpt;	// the last repeater number no programmed channel has
	cp_other_t other;
	uint32_t other_ms;
	rx_seen_t seen;		// the last CRC failures (CP_OPT_ACCEPT_BAD_CRC)
	// The hunt (4.2, 5.2): the candidates in order (indexes into cfg->chans), and what the current dwell waits for
	uint8_t hl[CP_CHANS_MAX];
	uint8_t hn;
	bool hunt_nbr;		// LCP: this round hunts the neighbor sites
	bool probe;		// waiting on a repeater a short LC or a status pointed at, for dwell_ms
	uint32_t dwell_ms;
	uint8_t pend_lsn;	// LCP: a Rest Channel heard on another site, kept until its site number matches
	uint8_t site_ok;	// LCP: a site whose number matched during this hunt
	bool round_heard;	// any Cap+ PDU during this hunt round
	bool no_system;		// a whole hunt round heard nothing (4.2 step 3)
	uint32_t status_ms;	// the last System Status, for its precedence over a short LC
	uint8_t status_lsn;
	// A call left as individual data (4.4): not followed again while the status still lists it
	uint8_t skip_lsn;	// 0 = none
	uint16_t skip_dst;
	cp_act_t act[2];	// queued actions, oldest first
	uint8_t nact;
	cp_stats_t st;
} cp_ms_t;

// The burst kinds cp_ms_burst takes (trbo.h)
typedef trbo_burst_t cp_burst_t;
#define CP_BURST_VOICE		TRBO_BURST_VOICE
#define CP_BURST_DATA		TRBO_BURST_DATA
#define CP_BURST_IDLE		TRBO_BURST_IDLE
#define CP_BURST_OTHER		TRBO_BURST_OTHER

void cp_ms_start(cp_ms_t *m, const cp_cfg_t *cfg, uint32_t now_ms);
void cp_ms_stop(cp_ms_t *m);
// A CSBK heard on slot (1, 2; 0 unknown) with color code cc. crc_ok: the standard CSBK check passed
void cp_ms_csbk(cp_ms_t *m, uint32_t now_ms, uint8_t slot, uint8_t cc, const uint8_t csbk[CP_CSBK_BYTES], bool crc_ok);
// A CACH short LC with a good CRC-8 (28 bits as dmr_call_short_lc gives it)
void cp_ms_slc(cp_ms_t *m, uint32_t now_ms, uint32_t slc);
// A voice LC (header, terminator or the embedded one) whose check passed
void cp_ms_lc(cp_ms_t *m, uint32_t now_ms, uint8_t slot, uint8_t cc, const uint8_t lc[9], bool terminator);
// Any burst with a sync on slot, for activity and the hunt's carrier check
void cp_ms_burst(cp_ms_t *m, uint32_t now_ms, uint8_t slot, uint8_t cc, cp_burst_t kind);
// Every 10-30 ms until false: the next action in *out
bool cp_ms_poll(cp_ms_t *m, uint32_t now_ms, cp_act_t *out);

// Whether a call is one the radio follows (4.4), for the engine and the tests
bool cp_ms_wants(const cp_ms_t *m, bool group, uint32_t dst, bool emergency);
// The programmed repeater for an LSN on the site in use: an index into cfg->chans, or -1
int cp_ms_chan(const cp_ms_t *m, uint8_t lsn);

#endif
