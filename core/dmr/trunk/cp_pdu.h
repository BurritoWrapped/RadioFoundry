// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// MOTOTRBO Capacity Plus PDUs (docs/spec/capacity-plus.md 3): the System Status CSBK and its fragments, the neighbor
// CSBK, the rest channel short LC and the voice LCs. Octets as the modem delivers them, CRC already checked by the
// caller (the standard CSBK, short LC and voice LC checks apply unchanged, 3.1). No state beyond the reassembler.
#ifndef RFOUNDRY_CP_PDU_H
#define RFOUNDRY_CP_PDU_H

#include <stdbool.h>
#include <stdint.h>

#define CP_FID			0x10u	// the Motorola feature set ID
#define CP_CSBK_BYTES		12u	// a CSBK with its CRC

// CSBK opcodes with FID 0x10 (3.2-3.7)
#define CP_OP_CALL_ALERT	0x1Fu
#define CP_OP_CALL_ALERT_ACK	0x20u
#define CP_OP_REVERT_ANNOUNCE	0x29u
#define CP_OP_REVERT_GRANT	0x2Au
#define CP_OP_UNKNOWN_3A	0x3Au
#define CP_OP_NEIGHBOR		0x3Bu
#define CP_OP_UNKNOWN_3C	0x3Cu
#define CP_OP_PREAMBLE		0x3Du
#define CP_OP_STATUS		0x3Eu

#define CP_SLCO_REST		0xFu	// the rest channel short LC (3.4), first data octet CP_FID

// Voice LC FLCOs (3.6)
#define CP_FLCO_GROUP		0x00u
#define CP_FLCO_PRIVATE		0x03u
#define CP_FLCO_GROUP_SETUP	0x04u
#define CP_FLCO_PRIVATE_SETUP	0x07u
#define CP_FLCO_RAS_BIT		0x20u	// 0x20, 0x23: the restricted access variants

#define CP_LSN_MAX		31u	// a Rest Channel LSN field is 5 bits; 0 = none
#define CP_LSN_MAP		16u	// LSNs the status bitmaps cover (1-16)
#define CP_FRAG_MAX		7u	// fragments in one status at most (3.2.3)
#define CP_FRAG_PAYLOAD		7u	// octets 3-9 of each fragment
#define CP_STATUS_MAX		(CP_FRAG_MAX * CP_FRAG_PAYLOAD)
#define CP_NEIGHBORS_MAX	6u
#define CP_ALL_CALL		255u	// the All Call talkgroup

// Fragment position, octet 2 bits 7-6 (3.2.1)
enum { CP_FRAG_MIDDLE = 0, CP_FRAG_LAST = 1, CP_FRAG_FIRST = 2, CP_FRAG_ONLY = 3 };

// LSN to repeater number (1-based) and slot (1 or 2), 1.2. LSN 0 gives repeater 0
static inline uint8_t cp_lsn_rpt(uint8_t lsn)
{
	return lsn == 0 ? 0u : (uint8_t)((lsn - 1u) / 2u + 1u);
}
static inline uint8_t cp_lsn_slot(uint8_t lsn)
{
	return (uint8_t)((lsn - 1u) % 2u + 1u);
}
static inline uint8_t cp_lsn(uint8_t rpt, uint8_t slot)
{
	return (uint8_t)(2u * (rpt - 1u) + slot);
}

// Octets 0-2 of any FID 0x10 CSBK. False when the FID isn't 0x10. frag, slot and rest_lsn are meaningful for the
// System Status, neighbor and 0x3A CSBKs only
typedef struct {
	uint8_t op;		// octet 0 bits 5-0
	uint8_t frag;		// CP_FRAG_*
	uint8_t slot;		// 1 or 2, from octet 2 bit 5
	uint8_t rest_lsn;	// octet 2 bits 4-0
} cp_csbk_hdr_t;
bool cp_csbk_hdr(const uint8_t csbk[CP_CSBK_BYTES], cp_csbk_hdr_t *out);

// A System Status's activity (3.2.2). Index i is LSN i + 1. An entry is set in a map only when it was read in full:
// a payload that ends inside an entry (a lost fragment) leaves it and every entry after it out (3.2.3, 4.6)
typedef struct {
	uint8_t rest_lsn;
	uint16_t group_map;		// bit i: a group call on LSN i + 1
	uint8_t tg[CP_LSN_MAP];		// its talkgroup
	uint16_t indiv_map;		// bit i: an individual call on LSN i + 1
	uint16_t indiv_id[CP_LSN_MAP];	// the called radio
	bool complete;			// the payload was read to its end (else entries past the cut are missing)
} cp_status_t;

// Parse len octets of reassembled payload. complete: the payload is a whole status (not only its first fragment)
void cp_status_parse(const uint8_t *payload, uint8_t len, uint8_t rest_lsn, bool complete, cp_status_t *out);

// Per-slot fragment reassembly (3.2.3), keyed by the CSBK's own slot bit (octet 2 bit 5)
typedef struct {
	uint8_t buf[CP_STATUS_MAX];
	uint8_t len;
	uint8_t n;		// fragments taken
	uint8_t buf_lsn;	// the first fragment's Rest Channel LSN
	bool open;		// a first fragment came and no last one yet
} cp_reasm_slot_t;
typedef struct {
	cp_reasm_slot_t s[2];
	uint32_t dropped;	// sequences dropped (a fragment out of order, too many fragments)
} cp_reasm_t;

void cp_reasm_reset(cp_reasm_t *r);
// A System Status CSBK (good CRC) in. True when a whole status is in *out (an only fragment, or a last one ending a
// sequence on its slot). On false *out still holds what the first fragment gives when partial is set: the Rest
// Channel LSN, and the entries the fragments so far hold in full (complete false)
bool cp_reasm_feed(cp_reasm_t *r, const uint8_t csbk[CP_CSBK_BYTES], cp_status_t *out, bool *partial);
// A CSBK on slot with a bad CRC: drops that slot's open sequence (slot 1 or 2; 0 drops both)
void cp_reasm_bad(cp_reasm_t *r, uint8_t slot);

// The neighbor CSBK (3.3)
typedef struct {
	uint8_t site;		// 1-15
	uint8_t rest_lsn;	// a hint (it may lag), 1-15
} cp_nbr_t;
typedef struct {
	uint8_t rest_lsn;	// this site's
	uint8_t site;
	bool flag;		// octet 3 bit 7, meaning unknown
	uint8_t n;
	cp_nbr_t nbr[CP_NEIGHBORS_MAX];
} cp_neighbor_t;
bool cp_neighbor_parse(const uint8_t csbk[CP_CSBK_BYTES], cp_neighbor_t *out);

// The rest channel short LC (3.4), a 28-bit word as dmr_call_short_lc gives it: SLCO in bits 27-24, d0 23-16,
// d1 15-8, d2 7-0. False for another SLCO or a first data octet other than CP_FID
bool cp_slc_parse(uint32_t slc, uint8_t *rest_lsn, uint8_t *site);

// A voice LC (header, terminator or embedded; 9 octets, check passed) of a Cap+ call (3.6): FID 0x10 FLCO 0x00,
// 0x03, 0x04, 0x07, 0x20, 0x23, and FID 0x00 FLCO 0x00 and 0x03. False for anything else
typedef struct {
	bool group;
	uint32_t dst;		// talkgroup or called radio
	uint32_t src;		// 0 when the LC doesn't give it
	uint8_t rest_lsn;	// FLCO 0x04 / 0x07: the new Rest Channel, 0 = none given
	bool emergency;		// service options bit 7
	bool privacy;		// bit 6
	uint8_t flco;
} cp_lc_t;
bool cp_lc_parse(const uint8_t lc[9], cp_lc_t *out);

// The preamble CSBK (3.5)
typedef struct {
	bool data;		// data follows (else a CSBK)
	bool group;
	uint8_t blocks;
	uint32_t dst;
	uint32_t src;
	uint8_t rest_lsn;	// 0 = none
} cp_preamble_t;
bool cp_preamble_parse(const uint8_t csbk[CP_CSBK_BYTES], cp_preamble_t *out);

#endif
