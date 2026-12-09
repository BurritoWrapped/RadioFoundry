// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// MOTOTRBO Connect Plus PDUs (docs/spec/connect-plus.md 3): the FID 0x06 CSBKs a receive-only follower reads, the site
// identity short LCs (SLCO 9 and 10) and the voice LCs on traffic channels. Octets as the modem delivers them, the
// standard CSBK, short LC and voice LC checks already done by the caller (3.1). No state
#ifndef RFOUNDRY_CNP_PDU_H
#define RFOUNDRY_CNP_PDU_H

#include <stdbool.h>
#include <stdint.h>

#define CNP_FID			0x06u	// the Connect Plus feature set ID
#define CNP_CSBK_BYTES		12u	// a CSBK with its CRC

// CSBK opcodes with FID 0x06 (3.2)
#define CNP_OP_NEIGHBOR		0x01u
#define CNP_OP_VOICE_GRANT	0x03u
#define CNP_OP_DATA_GRANT	0x06u
#define CNP_OP_FILE		0x0Au	// over-the-air file transfer announcement
#define CNP_OP_RELEASE		0x0Cu
#define CNP_OP_UNKNOWN_10	0x10u
#define CNP_OP_REG_REQUEST	0x11u
#define CNP_OP_REG_RESPONSE	0x12u
#define CNP_OP_AFFILIATION	0x18u
#define CNP_OP_EDR_ANNOUNCE	0x1Cu	// enhanced data revert window announcement
#define CNP_OP_EDR_GRANT	0x1Du

// The site identity short LCs (3.9)
#define CNP_SLCO_TRAFFIC	0x9u
#define CNP_SLCO_CONTROL	0xAu

// The voice grant's call type, octet 9 (3.3)
#define CNP_CALL_GROUP		0x02u
#define CNP_CALL_PRIVATE	0x03u

#define CNP_LCN_MAX		15u	// LCN 1-15; 0 is invalid (1.2)
#define CNP_NETWORK_MAX		0xFFFu	// 12 bits
#define CNP_NEIGHBORS_MAX	5u	// octets 2-6 (3.6)

// A CSBK's opcode when it is a Connect Plus one (FID 0x06) that may be decoded: false for another FID or with the
// protect flag set (3.1)
bool cnp_csbk_op(const uint8_t csbk[CNP_CSBK_BYTES], uint8_t *op);

// The voice channel grant (3.3). LCN 0 is passed on: the caller decides (it is never followed)
typedef struct {
	uint32_t src;
	uint32_t dst;		// talkgroup (group call) or called radio (private call)
	uint8_t lcn;		// 0-15
	uint8_t slot;		// 1 or 2
	uint8_t type;		// octet 9: CNP_CALL_* or another value
} cnp_grant_t;
bool cnp_grant_parse(const uint8_t csbk[CNP_CSBK_BYTES], cnp_grant_t *out);

// The data channel grant (3.4): target, LCN and slot
typedef struct {
	uint32_t target;
	uint8_t lcn;
	uint8_t slot;		// 1 or 2
} cnp_data_grant_t;
bool cnp_data_grant_parse(const uint8_t csbk[CNP_CSBK_BYTES], cnp_data_grant_t *out);

// The channel release (3.5): its target
bool cnp_release_parse(const uint8_t csbk[CNP_CSBK_BYTES], uint32_t *target);

// The neighbor site list (3.6): the site numbers in order, the 6 low bits of each entry, up to the first 0
typedef struct {
	uint8_t n;
	uint8_t site[CNP_NEIGHBORS_MAX];
} cnp_neighbor_t;
bool cnp_neighbor_parse(const uint8_t csbk[CNP_CSBK_BYTES], cnp_neighbor_t *out);

// A site identity short LC (3.9), a 28-bit word as dmr_call_short_lc gives it: SLCO in bits 27-24, d0 23-16, d1 15-8,
// d2 7-0. False for another SLCO
typedef struct {
	bool control;		// SLCO 10: the control channel's carrier; SLCO 9: a traffic repeater
	uint16_t network;	// 12 bits
	uint8_t site;
} cnp_slc_t;
bool cnp_slc_parse(uint32_t slc, cnp_slc_t *out);

// A voice LC (header, terminator or embedded; 9 octets, check passed) on a traffic channel (3.10): FLCO 0x00 group or
// 0x03 private, FID 0x00 or 0x10. False for anything else
typedef struct {
	bool group;
	uint32_t dst;
	uint32_t src;
	bool emergency;		// service options bit 7
	bool privacy;		// bit 6
} cnp_lc_t;
bool cnp_lc_parse(const uint8_t lc[9], cnp_lc_t *out);

#endif
