// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// MOTOTRBO Connect Plus PDUs (see cnp_pdu.h), layouts from docs/spec/connect-plus.md 3
#include <string.h>
#include "dmr/trunk/cnp_pdu.h"

#define PROTECT		0x40u	// octet 0 bit 6
#define FLCO_GROUP	0x00u
#define FLCO_PRIVATE	0x03u
#define FID_STD		0x00u
#define FID_MOTOROLA	0x10u

static uint32_t rd24(const uint8_t *p)
{
	return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
}

bool cnp_csbk_op(const uint8_t csbk[CNP_CSBK_BYTES], uint8_t *op)
{
	if (csbk[1] != CNP_FID || (csbk[0] & PROTECT)) {
		return false;
	}
	*op = csbk[0] & 0x3Fu;
	return true;
}

static bool is_op(const uint8_t csbk[CNP_CSBK_BYTES], uint8_t want)
{
	uint8_t op;
	return cnp_csbk_op(csbk, &op) && op == want;
}

// An LCN and slot octet (3.3, 3.4): bits 7-4 the LCN, bit 3 the slot
static void lcn_slot(uint8_t v, uint8_t *lcn, uint8_t *slot)
{
	*lcn = (uint8_t)(v >> 4);
	*slot = (uint8_t)(((v >> 3) & 1u) + 1u);
}

bool cnp_grant_parse(const uint8_t csbk[CNP_CSBK_BYTES], cnp_grant_t *out)
{
	if (!is_op(csbk, CNP_OP_VOICE_GRANT)) {
		return false;
	}
	out->src = rd24(&csbk[2]);
	out->dst = rd24(&csbk[5]);
	lcn_slot(csbk[8], &out->lcn, &out->slot);
	out->type = csbk[9];
	return true;
}

bool cnp_data_grant_parse(const uint8_t csbk[CNP_CSBK_BYTES], cnp_data_grant_t *out)
{
	if (!is_op(csbk, CNP_OP_DATA_GRANT)) {
		return false;
	}
	out->target = rd24(&csbk[2]);
	lcn_slot(csbk[5], &out->lcn, &out->slot);
	return true;
}

bool cnp_release_parse(const uint8_t csbk[CNP_CSBK_BYTES], uint32_t *target)
{
	if (!is_op(csbk, CNP_OP_RELEASE)) {
		return false;
	}
	*target = rd24(&csbk[2]);
	return true;
}

bool cnp_neighbor_parse(const uint8_t csbk[CNP_CSBK_BYTES], cnp_neighbor_t *out)
{
	if (!is_op(csbk, CNP_OP_NEIGHBOR)) {
		return false;
	}
	memset(out, 0, sizeof(*out));
	// 6-bit entries as two decoders read them; bits 7-6 are unknown (3.6, 9 question 6)
	for (uint8_t i = 0; i < CNP_NEIGHBORS_MAX; i++) {
		uint8_t s = csbk[2 + i] & 0x3Fu;
		if (s == 0) {
			break;
		}
		out->site[out->n++] = s;
	}
	return true;
}

bool cnp_slc_parse(uint32_t slc, cnp_slc_t *out)
{
	uint8_t slco = (uint8_t)((slc >> 24) & 0x0Fu);
	if (slco != CNP_SLCO_TRAFFIC && slco != CNP_SLCO_CONTROL) {
		return false;
	}
	uint8_t d0 = (uint8_t)(slc >> 16), d1 = (uint8_t)(slc >> 8), d2 = (uint8_t)slc;
	out->control = slco == CNP_SLCO_CONTROL;
	out->network = (uint16_t)(((uint16_t)d0 << 4) | (d1 >> 4));
	out->site = (uint8_t)(((d1 & 0x0Fu) << 4) | (d2 >> 4));
	return true;
}

bool cnp_lc_parse(const uint8_t lc[9], cnp_lc_t *out)
{
	uint8_t flco = lc[0] & 0x3Fu;
	if ((lc[0] & 0x80u) || (flco != FLCO_GROUP && flco != FLCO_PRIVATE) ||
	    (lc[1] != FID_STD && lc[1] != FID_MOTOROLA)) {
		return false;	// protected, another FLCO or another FID
	}
	out->group = flco == FLCO_GROUP;
	out->dst = rd24(&lc[3]);
	out->src = rd24(&lc[6]);
	out->emergency = (lc[2] & 0x80u) != 0;
	out->privacy = (lc[2] & 0x40u) != 0;
	return true;
}
