// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// A MOTOTRBO trunked system on the radio, receive only: Capacity Plus, Linked Capacity Plus (docs/spec/capacity-plus.md)
// or Connect Plus (connect-plus.md), all of channel kind 6 (mototrbo-trunked-codeplug.md). The codeplug's system
// record is read into a radio_cp_setup_t (radio_capplus_cp.c); the radio core runs the system kind's engine on it
// (dmr/trunk/cp_ms.h or cnp_ms.h, one driver shape, trbo.h) while a channel of the kind is selected (radio_capplus.c).
#ifndef RFOUNDRY_RADIO_CAPPLUS_H
#define RFOUNDRY_RADIO_CAPPLUS_H

#include <stdbool.h>
#include <stdint.h>
#include "config.h"

#if CONFIG_DMR_CAPPLUS
#include "dmr/trunk/cp_ms.h"
#include "dmr/trunk/cnp_ms.h"
#include "codeplug/codeplug.h"
#include "radio/radio.h"	// radio_cp_brief_t

#define RADIO_CP_SYSTEMS	8	// the codeplug's system records 0-7

typedef struct {
	union {
		cp_cfg_t cfg;	// Capacity Plus and LCP. own_id 0: the radio's DMR ID, when it fits in 16 bits
		cnp_cfg_t cnp;	// Connect Plus. own_id 0: the radio's DMR ID (radio_cp_talk)
	};
	uint8_t kind;		// RADIO_CP_KIND_* (radio.h)
	uint8_t sys;		// codeplug system n
	uint8_t fb_hold_s;	// fallback hold time, 0 = the default
	uint16_t fb_chan;	// the system's fallback channel, 0 = none, and its name check
	uint16_t fb_check;
} radio_cp_setup_t;

// System n of the codeplug into s, with no talkgroups: false (s zeroed) when it is absent, not of type 6, of a system
// kind this build doesn't know or not usable (no trunked repeater; on Connect Plus, no control channel repeater)
bool radio_cp_load(uint8_t n, radio_cp_setup_t *s);
// The channel's talkgroups into s, replacing the last channel's: on Capacity Plus the RX group list's and the contact's
// 1-254 (255 for All Call) in the listen bitmap, on Connect Plus their 24-bit IDs in list order. The radio's own ID
// when the system names none
void radio_cp_talk(const channel_t *ch, radio_cp_setup_t *s);
// Whether system n is usable
bool radio_cp_usable(uint8_t n);
// System n's name (CODEPLUG_NAME_LEN + 1 bytes); false when it is absent or not of type 6
bool radio_cp_name(uint8_t n, char *name);

// --- The radio core's side (radio_capplus.c): the engine on the channel's system, the DMR stack's bursts and short
// LCs fed to it. radio_sm.c tunes where it says and configures the stack. All of these run on the radio task ---

// How long a repeater number no programmed repeater has stays on the screen (capacity-plus.md 4.6, connect-plus.md 4.2)
#define RADIO_CP_UNMAPPED_MS	CP_OTHER_MS

// A channel of the kind selected: its system loaded (nothing started yet). False: unavailable (no usable system)
bool radio_cp_select(const channel_t *ch);
// Whether ch is another channel of the system running: then its talkgroups and own ID replace the last channel's
// and the engine stays where it is
bool radio_cp_same(const channel_t *ch);
// Start the engine on the system selected; hear_all: digital monitor on (follow every call)
void radio_cp_begin(uint32_t now_ms, bool hear_all);
// Stop the engine; the channel's system is kept for the screens (radio_cp_off forgets it too)
void radio_cp_leave(void);
void radio_cp_off(void);
bool radio_cp_on(void);
// Digital monitor on or off while the engine runs
void radio_cp_monitor(bool hear_all);
// Each radio tick: the stack's new short LC to the engine, then its next action (false: none)
bool radio_cp_poll(uint32_t now_ms, trbo_act_t *out);
// What the radio core configures the stack from, whichever engine runs
typedef struct {
	trbo_state_t state;
	uint8_t on_slot;	// 0 both, 1, 2
	uint32_t own_id;	// the system's ID, 0 none
	bool call_group;	// following: the call
	uint32_t call_dst, call_src;
} radio_cp_drive_t;
void radio_cp_drive(radio_cp_drive_t *d);
// The slot the stack takes calls on when the engine listens to slot (0 both): that slot, else on a Rest Channel's
// repeater the Rest Channel's slot (a Capacity Plus call starts there), else 1
uint8_t radio_cp_ts(uint8_t slot);
// The radio core tuned for the engine (counted for the debug link)
void radio_cp_tuned(void);
// What the screens show (radio_view_t.cp), as of now
void radio_cp_brief(uint32_t now_ms, radio_cp_brief_t *b);

// The whole state for the debug link (debuglink_view_capplus.c), copied consistently from another task. The counters
// are the running engine's: a Connect Plus one leaves the Capacity Plus only ones 0 and fills its own
typedef struct {
	radio_cp_brief_t b;
	uint8_t site;		// LCP and Connect Plus: the site in use, 0 on Cap+
	uint8_t rpt;		// the repeater listened to (its number), 0 none
	uint8_t slot;		// 0 both (the Rest Channel), 1, 2
	uint8_t cc;
	uint32_t rx_hz;
	bool confirmed;		// a System Status or neighbor CSBK heard since the start
	uint8_t nchans;
	uint32_t own_id;
	uint16_t loss_ms;	// the Rest Channel loss time in force
	uint8_t unmapped_rpt;	// the last repeater number no programmed repeater has (kept), 0 none
	cp_call_t call;		// the call followed, or the last one (Connect Plus: call.lsn 0)
	cp_stats_t st;
	// Connect Plus (connect-plus.md 4): the Network ID programmed, the control channel, the last voice grant heard
	uint16_t network;
	uint8_t ctl_lcn;	// 0 none
	uint8_t ctl_slot;	// 0 not known yet
	cnp_grant_t grant;
	uint16_t other_net;	// another network heard while hunting
	uint32_t grants, data, releases, held, wrong_rpt;
	uint32_t tunes;		// retunes the radio core made for the engine
	uint32_t taps;		// bursts the RX tap saw
	uint32_t taken;		// of them, the Capacity Plus CSBKs kept from the stack
	uint32_t slc_fed;	// short LCs given to the engine
} radio_cp_view_t;
void radio_cp_view(radio_cp_view_t *out);
#endif

#endif
