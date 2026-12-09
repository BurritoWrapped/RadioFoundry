// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// MOTOTRBO Capacity Plus PDUs (see cp_pdu.h). Layouts from docs/spec/capacity-plus.md 3.2-3.6.
#include <string.h>
#include "dmr/trunk/cp_pdu.h"

bool cp_csbk_hdr(const uint8_t csbk[CP_CSBK_BYTES], cp_csbk_hdr_t *out)
{
	memset(out, 0, sizeof(*out));
	if (csbk[1] != CP_FID) {
		return false;
	}
	out->op = csbk[0] & 0x3Fu;
	out->frag = csbk[2] >> 6;
	out->slot = (uint8_t)(((csbk[2] >> 5) & 1u) + 1u);
	out->rest_lsn = csbk[2] & 0x1Fu;
	return true;
}

// --- System Status payload (3.2.2) ---

typedef struct {
	const uint8_t *p;
	uint8_t len;
	uint8_t pos;
} rd_t;

static bool has(const rd_t *r, uint8_t n)
{
	return (unsigned)r->pos + n <= r->len;
}

// The entries of one group bitmap: false when the payload ends inside one (it and the rest are left out)
static bool groups(rd_t *r, uint8_t base, cp_status_t *out)
{
	if (!has(r, 1)) {
		return false;
	}
	uint8_t map = r->p[r->pos++];
	for (uint8_t b = 0; b < 8; b++) {
		if (!(map & (0x80u >> b))) {
			continue;
		}
		if (!has(r, 1)) {
			return false;
		}
		uint8_t i = (uint8_t)(base + b);
		out->tg[i] = r->p[r->pos++];
		out->group_map |= (uint16_t)(1u << i);
	}
	return true;
}

// The entries of one individual bitmap whose octet was already read, 2 octets each
static bool indivs(rd_t *r, uint8_t map, uint8_t base, cp_status_t *out)
{
	for (uint8_t b = 0; b < 8; b++) {
		if (!(map & (0x80u >> b))) {
			continue;
		}
		if (!has(r, 2)) {
			return false;
		}
		uint8_t i = (uint8_t)(base + b);
		out->indiv_id[i] = (uint16_t)((r->p[r->pos] << 8) | r->p[r->pos + 1]);
		r->pos += 2;
		out->indiv_map |= (uint16_t)(1u << i);
	}
	return true;
}

static bool status_read(rd_t *r, cp_status_t *out)
{
	if (!groups(r, 0, out) || !groups(r, 8, out)) {
		return false;
	}
	if (!has(r, 1)) {
		return false;
	}
	// Any nonzero flag means an individual section follows; 0x80 and 0x90 are captured, bit 4 unexplained (3.2.2)
	if (r->p[r->pos++] == 0) {
		return true;
	}
	if (!has(r, 1)) {
		return false;
	}
	if (!indivs(r, r->p[r->pos++], 0, out)) {
		return false;
	}
	// The octet after the LSN 1-8 IDs is assumed to be the LSN 9-16 bitmap (3.2.2 "U" row). Read only when present
	// and nonzero: a payload that stops before it is still whole, as no capture shows it set
	if (!has(r, 1) || r->p[r->pos] == 0) {
		return true;
	}
	uint8_t map = r->p[r->pos++];
	return indivs(r, map, 8, out);
}

void cp_status_parse(const uint8_t *payload, uint8_t len, uint8_t rest_lsn, bool complete, cp_status_t *out)
{
	memset(out, 0, sizeof(*out));
	out->rest_lsn = rest_lsn;
	rd_t r = { payload, len, 0 };
	out->complete = status_read(&r, out) && complete;
}

// --- Reassembly (3.2.3) ---

void cp_reasm_reset(cp_reasm_t *r)
{
	memset(r, 0, sizeof(*r));
}

static void drop(cp_reasm_t *r, cp_reasm_slot_t *s)
{
	if (s->open) {
		r->dropped++;
	}
	s->open = false;
	s->len = 0;
	s->n = 0;
}

static void append(cp_reasm_slot_t *s, const uint8_t csbk[CP_CSBK_BYTES])
{
	memcpy(s->buf + s->len, csbk + 3, CP_FRAG_PAYLOAD);
	s->len = (uint8_t)(s->len + CP_FRAG_PAYLOAD);
	s->n++;
}

bool cp_reasm_feed(cp_reasm_t *r, const uint8_t csbk[CP_CSBK_BYTES], cp_status_t *out, bool *partial)
{
	cp_csbk_hdr_t h;
	*partial = false;
	memset(out, 0, sizeof(*out));
	if (!cp_csbk_hdr(csbk, &h) || h.op != CP_OP_STATUS) {
		return false;
	}
	// Every fragment names the Rest Channel, whatever becomes of the sequence (3.2.1)
	out->rest_lsn = h.rest_lsn;
	*partial = true;
	cp_reasm_slot_t *s = &r->s[h.slot - 1u];
	// Every fragment of one status carries the same Rest Channel (3.2.3, mark S): one that doesn't belongs to
	// another status, so the open sequence is dropped rather than joined to it
	if (s->open && (h.frag == CP_FRAG_MIDDLE || h.frag == CP_FRAG_LAST) && h.rest_lsn != s->buf_lsn) {
		drop(r, s);
		return false;
	}
	switch (h.frag) {
	case CP_FRAG_ONLY:
		// An only fragment on a slot with a sequence open ends that sequence unfinished
		drop(r, s);
		cp_status_parse(csbk + 3, CP_FRAG_PAYLOAD, h.rest_lsn, true, out);
		*partial = false;
		return true;
	case CP_FRAG_FIRST:
		drop(r, s);
		append(s, csbk);
		s->open = true;
		s->buf_lsn = h.rest_lsn;
		cp_status_parse(s->buf, s->len, h.rest_lsn, false, out);
		return false;
	case CP_FRAG_MIDDLE:
		if (!s->open) {
			r->dropped++;
			return false;
		}
		// Room must stay for the last fragment: at most 7 in all (3.2.3)
		if (s->n + 1u >= CP_FRAG_MAX) {
			drop(r, s);
			return false;
		}
		append(s, csbk);
		cp_status_parse(s->buf, s->len, h.rest_lsn, false, out);
		return false;
	default:	// CP_FRAG_LAST
		if (!s->open) {
			r->dropped++;
			return false;
		}
		append(s, csbk);
		cp_status_parse(s->buf, s->len, h.rest_lsn, true, out);
		s->open = false;
		s->len = 0;
		s->n = 0;
		*partial = false;
		return true;
	}
}

void cp_reasm_bad(cp_reasm_t *r, uint8_t slot)
{
	for (uint8_t i = 0; i < 2; i++) {
		if (slot == 0 || slot == i + 1u) {
			drop(r, &r->s[i]);
		}
	}
}

// --- Neighbor CSBK (3.3) ---

bool cp_neighbor_parse(const uint8_t csbk[CP_CSBK_BYTES], cp_neighbor_t *out)
{
	memset(out, 0, sizeof(*out));
	if (csbk[1] != CP_FID || (csbk[0] & 0x3Fu) != CP_OP_NEIGHBOR) {
		return false;
	}
	out->rest_lsn = csbk[2] & 0x1Fu;
	out->flag = (csbk[3] & 0x80u) != 0;
	out->site = (csbk[3] >> 3) & 0x0Fu;
	out->n = csbk[3] & 0x07u;
	if (out->n > CP_NEIGHBORS_MAX) {
		out->n = CP_NEIGHBORS_MAX;	// 7 read as 6
	}
	for (uint8_t i = 0; i < out->n; i++) {
		out->nbr[i].site = csbk[4 + i] >> 4;
		out->nbr[i].rest_lsn = csbk[4 + i] & 0x0Fu;
	}
	return true;
}

// --- Rest channel short LC (3.4) ---

bool cp_slc_parse(uint32_t slc, uint8_t *rest_lsn, uint8_t *site)
{
	if (((slc >> 24) & 0x0Fu) != CP_SLCO_REST || ((slc >> 16) & 0xFFu) != CP_FID) {
		return false;
	}
	*rest_lsn = (uint8_t)((slc >> 8) & 0x1Fu);
	*site = (uint8_t)((slc & 0xFFu) >> 3);
	return true;
}

// --- Voice LC (3.6) ---

bool cp_lc_parse(const uint8_t lc[9], cp_lc_t *out)
{
	memset(out, 0, sizeof(*out));
	// A protected LC's fields can't be read
	if (lc[0] & 0x80u) {
		return false;
	}
	uint8_t flco = lc[0] & 0x3Fu;
	uint8_t fid = lc[1];
	out->flco = flco;
	out->emergency = (lc[2] & 0x80u) != 0;
	out->privacy = (lc[2] & 0x40u) != 0;
	uint32_t dst = ((uint32_t)lc[3] << 16) | ((uint32_t)lc[4] << 8) | lc[5];
	uint32_t src = ((uint32_t)lc[6] << 16) | ((uint32_t)lc[7] << 8) | lc[8];
	bool std = fid == 0x00u || fid == CP_FID;
	if (std && (flco == CP_FLCO_GROUP || (fid == CP_FID && flco == (CP_FLCO_GROUP | CP_FLCO_RAS_BIT)))) {
		out->group = true;
		out->dst = dst;
		out->src = src;
		return true;
	}
	if (std && (flco == CP_FLCO_PRIVATE || (fid == CP_FID && flco == (CP_FLCO_PRIVATE | CP_FLCO_RAS_BIT)))) {
		out->dst = dst;
		out->src = src;
		return true;
	}
	if (fid != CP_FID || (flco != CP_FLCO_GROUP_SETUP && flco != CP_FLCO_PRIVATE_SETUP)) {
		return false;
	}
	// Octets 3 (and 4 for a group) and octet 6 bits 7-5 are unknown (3.6): not read
	out->group = flco == CP_FLCO_GROUP_SETUP;
	out->dst = out->group ? lc[5] : (uint32_t)((lc[4] << 8) | lc[5]);
	out->rest_lsn = lc[6] & 0x1Fu;
	out->src = (uint32_t)((lc[7] << 8) | lc[8]);
	return true;
}

// --- Preamble CSBK (3.5) ---

bool cp_preamble_parse(const uint8_t csbk[CP_CSBK_BYTES], cp_preamble_t *out)
{
	memset(out, 0, sizeof(*out));
	if (csbk[1] != CP_FID || (csbk[0] & 0x3Fu) != CP_OP_PREAMBLE) {
		return false;
	}
	out->data = (csbk[2] & 0x80u) != 0;
	out->group = (csbk[2] & 0x40u) != 0;
	out->blocks = csbk[3];
	// A group ID in octet 6, an individual one in octets 5-6, the octets above zero: read as one 24-bit field
	out->dst = ((uint32_t)csbk[4] << 16) | ((uint32_t)csbk[5] << 8) | csbk[6];
	out->rest_lsn = csbk[7] & 0x0Fu;
	out->src = (uint32_t)((csbk[8] << 8) | csbk[9]);
	return true;
}
