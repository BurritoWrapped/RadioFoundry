// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// What the MOTOTRBO trunked receive engines share: the Capacity Plus one (cp_ms.h, docs/spec/capacity-plus.md) and the
// Connect Plus one (cnp_ms.h, docs/spec/connect-plus.md) have the same driver shape, so the radio core drives either
// (core/radio/radio_capplus.c): a programmed repeater, the states, the burst kinds fed in and the tune action out.
// Receive only: nothing here transmits. No HAL or RTOS header
#ifndef RFOUNDRY_TRBO_H
#define RFOUNDRY_TRBO_H

#include <stdbool.h>
#include <stdint.h>

// A programmed repeater: Capacity Plus's repeater number (1-16) and LCP site (1-15), or Connect Plus's LCN (1-15) and
// site (1-255)
typedef struct {
	uint8_t site;		// 0 on a Capacity Plus system
	uint8_t num;		// the repeater number or LCN
	uint8_t cc;		// color code 0-15
	uint8_t flags;		// the engine's (CP_CHAN_*, CNP_CHAN_*)
	uint32_t rx_hz;		// the radio receives here (the repeater's transmit)
	uint32_t tx_hz;		// display only: the engines never transmit
} trbo_chan_t;

typedef enum {
	TRBO_OFF = 0,
	TRBO_HUNT,	// looking for the Rest Channel or the control channel
	TRBO_CAMPED,	// on it
	TRBO_FOLLOW,	// on a call's slot
} trbo_state_t;

// A system of another kind heard while hunting, for the screen
typedef enum {
	TRBO_OTHER_NONE = 0,
	TRBO_OTHER_TIER3,		// FID 0 Aloha or C_SYS_Parms: an ETSI Tier III system
	TRBO_OTHER_CONNECT_PLUS,	// FID 0x06 CSBKs, SLCO 9 / 10
	TRBO_OTHER_CAPMAX,		// FID 0x10 Capacity Max opcodes, SLCO 14
	TRBO_OTHER_CAPPLUS,		// FID 0x10 System Status or neighbor CSBKs, SLCO 15
	TRBO_OTHER_NETWORK,		// Connect Plus with another Network ID than the codeplug's
} trbo_other_t;

// The burst kinds the engines take (a subset of the stack's, so they need no HAL header)
typedef enum {
	TRBO_BURST_VOICE = 0,	// a voice burst (any of A-F)
	TRBO_BURST_DATA,	// a data header or data block
	TRBO_BURST_IDLE,	// an idle burst
	TRBO_BURST_OTHER,	// anything else with a sync
} trbo_burst_t;

typedef enum {
	TRBO_ACT_NONE = 0,
	TRBO_ACT_TUNE,		// listen to chan, slot (0 both)
} trbo_act_type_t;

typedef struct {
	trbo_act_type_t type;
	trbo_chan_t chan;
	uint8_t slot;
} trbo_act_t;

#endif
