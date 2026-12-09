// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The Connect Plus receive engine (docs/spec/connect-plus.md 4, 5): hunt for the site's control channel among the
// programmed control channel repeaters, camp on it, follow the voice grants of interest to their traffic slot and come
// back. Receive only: it never transmits. The same driver shape as the Capacity Plus engine (cp_ms.h, trbo.h): the
// radio core feeds it what the DMR stack hears and polls it for where to listen; it never calls the HAL or an RTOS.
#ifndef RFOUNDRY_CNP_MS_H
#define RFOUNDRY_CNP_MS_H

#include <stdbool.h>
#include <stdint.h>
#include "dmr/trunk/cnp_pdu.h"
#include "dmr/trunk/trbo.h"

#define CNP_CHANS_MAX		32u	// programmed repeaters over all sites
#define CNP_TG_MAX		33u	// talkgroups listened to: an RX group list and the channel's contact

// Timers and constants (4.5). The design values are the spec's choices, not observed facts
#define CNP_HUNT_DWELL_MS	500u	// on a candidate control channel repeater
#define CNP_CONFIRM_WORDS	2u	// short LCs with the same content that confirm (4.1)
#define CNP_LOSS_MS		2000u	// control channel loss time: nothing good for this long
#define CNP_HANG_MS		3000u	// traffic hang time after the last voice or terminator
#define CNP_TRAFFIC_LOSS_MS	1000u	// no sync of any kind on the followed slot
#define CNP_REGRANT_MS		4000u	// re-grant hold time
#define CNP_NBR_LIFE_MS		60000u	// neighbor list lifetime without a repeat
#define CNP_OTHER_MS		10000u	// how long another system's kind is shown (cnp_ms_t.other)

#define CNP_CHAN_CONTROL	0x02u	// trbo_chan_t.flags: a control channel repeater (1.3)

// Options: the same bits as the Capacity Plus ones (CP_OPT_*), so one codeplug word serves both
#define CNP_OPT_PRIVATE		0x0002u	// follow private calls to own_id
#define CNP_OPT_MONITOR		0x0004u	// follow every group and private call

typedef struct {
	uint32_t own_id;		// 24 bits; 0: private calls are never ours
	uint16_t opts;			// CNP_OPT_*
	uint16_t loss_ms;		// 0 = CNP_LOSS_MS
	uint16_t network;		// 12 bits; 0 = any
	uint8_t home_site;		// the site to start on (0: the first programmed)
	uint8_t nchans;
	trbo_chan_t chans[CNP_CHANS_MAX];	// in hunt order within a site
	uint8_t ntg;
	uint32_t tg[CNP_TG_MAX];	// talkgroups listened to, first = highest priority (4.3)
} cnp_cfg_t;

// The call being followed (FOLLOW), or the last one
typedef struct {
	bool group;
	uint32_t dst;
	uint32_t src;		// the grant's, then the voice LC's
	uint32_t grant_src;	// the source the grant named last (the re-grant hold's)
	uint8_t lcn;
	uint8_t slot;
	bool emergency;		// from the voice LC (3.10): the grant has no flag
	bool privacy;
	bool voice;		// a voice LC or voice burst was heard
	uint32_t start_ms;
} cnp_call_t;

typedef struct {
	uint32_t csbk;		// FID 0x06 CSBKs with a good CRC
	uint32_t crc_bad;	// CSBKs with a bad CRC, dropped
	uint32_t slc;		// SLCO 9 and 10 words
	uint32_t grants;	// voice grants heard while camped
	uint32_t data;		// data grants
	uint32_t releases;	// channel releases
	uint32_t unknown;	// FID 0x06 CSBKs known but not used (3.2), and unknown opcodes
	uint32_t followed;
	uint32_t returns;
	uint32_t held;		// grants not followed for the re-grant hold (4.4)
	uint32_t hunts;
	uint32_t unmapped;	// an LCN no programmed repeater of the site has (4.2); last in cnp_ms_t.unmapped_lcn
	uint32_t wrong_rpt;	// a followed repeater named another network or site (4.4)
	uint32_t foreign_cc;	// bursts with another color code than the repeater's
} cnp_stats_t;

typedef struct {
	const cnp_cfg_t *cfg;
	trbo_state_t state;
	uint8_t site;		// the site in use
	uint8_t on_chan;	// index into cfg->chans of the repeater listened to
	uint8_t on_slot;	// 0 both, 1, 2
	uint8_t ctl_chan;	// the control channel repeater (camped or last), an index; CNP_CHANS_MAX none
	uint8_t ctl_slot;	// its control slot, 0 unknown
	bool confirmed;		// a control channel was confirmed since start
	uint32_t tuned_ms;	// when the engine last tuned
	uint32_t heard_ms;	// last good PDU on the control channel (the loss timer)
	uint32_t voice_ms;	// last voice or terminator on the followed slot (the hang time)
	uint32_t sync_ms;	// last burst of any kind on the followed slot (the traffic loss time)
	// The hunt (4.1): candidates (indexes into cfg->chans), in order
	uint8_t hl[CNP_CHANS_MAX];
	uint8_t hn;
	uint8_t hunt_i;
	bool no_system;		// a whole round confirmed nothing
	// Short LC words in a row (4.1), on the repeater listened to
	uint32_t slc_word;
	uint8_t slc_n;
	bool slc10_ok;		// an SLCO 10 of this system and site heard on the candidate
	uint8_t csbk_slot;	// hunting: the slot a good FID 0x06 CSBK came on, 0 none
	cnp_call_t call;
	cnp_grant_t grant;	// the last voice grant heard
	// The re-grant hold (4.4): the call just left
	bool hold;
	uint8_t hold_lcn, hold_slot;
	uint32_t hold_dst, hold_src, hold_ms;
	// The neighbor list of the site in use (3.6, 5)
	cnp_neighbor_t nbr;
	uint32_t nbr_ms;
	uint8_t unmapped_lcn;	// the last LCN no programmed repeater has
	uint8_t heard_site;	// the last site a short LC named
	trbo_other_t other;
	uint16_t other_net;	// TRBO_OTHER_NETWORK: the Network ID heard
	uint32_t other_ms;
	trbo_act_t act[2];	// queued actions, oldest first
	uint8_t nact;
	cnp_stats_t st;
} cnp_ms_t;

void cnp_ms_start(cnp_ms_t *m, const cnp_cfg_t *cfg, uint32_t now_ms);
void cnp_ms_stop(cnp_ms_t *m);
// A CSBK heard on slot (1, 2; 0 unknown) with color code cc. crc_ok: the standard CSBK check passed
void cnp_ms_csbk(cnp_ms_t *m, uint32_t now_ms, uint8_t slot, uint8_t cc, const uint8_t csbk[CNP_CSBK_BYTES], bool crc_ok);
// A CACH short LC with a good CRC-8 (28 bits as dmr_call_short_lc gives it)
void cnp_ms_slc(cnp_ms_t *m, uint32_t now_ms, uint32_t slc);
// A voice LC (header, terminator or the embedded one) whose check passed
void cnp_ms_lc(cnp_ms_t *m, uint32_t now_ms, uint8_t slot, uint8_t cc, const uint8_t lc[9], bool terminator);
// Any burst with a sync on slot
void cnp_ms_burst(cnp_ms_t *m, uint32_t now_ms, uint8_t slot, uint8_t cc, trbo_burst_t kind);
// Every 10-30 ms until false: the next action in *out
bool cnp_ms_poll(cnp_ms_t *m, uint32_t now_ms, trbo_act_t *out);

// Whether a grant's call is one the radio follows (4.3), for the engine and the tests
bool cnp_ms_wants(const cnp_ms_t *m, uint8_t type, uint32_t dst);
// The programmed repeater for an LCN on the site in use: an index into cfg->chans, or -1
int cnp_ms_chan(const cnp_ms_t *m, uint8_t lcn);

#endif
