// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 keys in the codeplug's traffic key family (p25_keystore.h, docs/spec/p25-keyload.md 4)
#include "config.h"
#if CONFIG_P25_KEYLOAD	// the whole file
#include <string.h>
#include "p25/p25_keystore.h"
#include "codeplug/codeplug_kv.h"
#include "codeplug/codeplug_records.h"
#include "codeplug/codeplug_tag.h"

#define TRAFFIC_MAX	0x0400u		// the family's size (channel-modes.md 5.4)
#define SYSTEMS_MAX	0xFFu		// system numbers 0-254
#define REC_MAX		(P25_KEY_REC_HDR + P25_KMM_KEY_MAX)
static const char SYSTEM_NAME[] = "P25 Keys";

static void wr16le(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static uint16_t rd16le(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

// The P25 key system's number, CODEPLUG_SYSTEM_NONE when there is none; *free_n the lowest number a radio runs
// that no system has (CODEPLUG_SYSTEM_NONE when all are taken)
static uint8_t key_system(uint8_t *free_n)
{
	uint8_t used[(SYSTEMS_MAX + 7u) / 8u] = { 0 };
	uint8_t v[4];
	uint8_t found = CODEPLUG_SYSTEM_NONE;
	codeplug_kv_cursor_t c;
	uint16_t k;
	int len;
	codeplug_kv_begin(&c, CODEPLUG_KEY_SYSTEM, (uint16_t)(CODEPLUG_KEY_SYSTEM + SYSTEMS_MAX - 1u));
	while ((len = codeplug_kv_next(&c, &k, v, sizeof v)) >= 0) {
		unsigned n = k - CODEPLUG_KEY_SYSTEM;
		used[n / 8u] |= (uint8_t)(1u << (n % 8u));
		if (len >= 1 && v[0] == P25_KEY_SYSTYPE && (found == CODEPLUG_SYSTEM_NONE || n < found)) {
			found = (uint8_t)n;
		}
	}
	if (free_n != NULL) {
		*free_n = CODEPLUG_SYSTEM_NONE;
		for (unsigned n = 0; n < CODEPLUG_SYSTEMS_RUN; n++) {
			if ((used[n / 8u] & (1u << (n % 8u))) == 0u) {
				*free_n = (uint8_t)n;
				break;
			}
		}
	}
	return found;
}

// The next P25 key of system after slot *at (start at -1): its record into v (REC_MAX), its length; -1 at the end
static int next_key(uint8_t system, int *at, uint8_t *v)
{
	codeplug_kv_cursor_t c;
	uint16_t k;
	int len;
	if (*at + 1 >= (int)TRAFFIC_MAX) {
		return -1;
	}
	// The area's order isn't the slots' order: the lowest matching slot after *at, so a listing is stable
	uint8_t tmp[REC_MAX];
	int best = -1, best_len = -1;
	codeplug_kv_begin(&c, (uint16_t)(CODEPLUG_KEY_TRAFFIC + *at + 1), (uint16_t)(CODEPLUG_KEY_TRAFFIC + TRAFFIC_MAX - 1u));
	while ((len = codeplug_kv_next(&c, &k, tmp, sizeof tmp)) >= 0) {
		int n = k - CODEPLUG_KEY_TRAFFIC;
		if (len < (int)P25_KEY_REC_HDR || len > (int)REC_MAX || tmp[0] != system || (best >= 0 && n > best)) {
			continue;
		}
		best = n;
		best_len = len;
		memcpy(v, tmp, (size_t)len);
	}
	memset(tmp, 0, sizeof tmp);
	if (best >= 0) {
		*at = best;
	}
	return best_len;
}

static void info_of(const uint8_t *v, p25_key_info_t *out)
{
	out->alg = v[1];
	out->key_id = rd16le(&v[2]);
	out->kek = (v[4] & P25_KEY_FLAG_KEK) != 0u;
	out->keyset = v[5];
	out->sln = rd16le(&v[6]);
}

static bool key_at(int index, p25_key_info_t *out)
{
	uint8_t system = key_system(NULL);
	uint8_t v[REC_MAX];
	int at = -1, i = 0;
	if (system == CODEPLUG_SYSTEM_NONE) {
		return false;
	}
	while (next_key(system, &at, v) >= 0) {
		if (i++ == index) {
			info_of(v, out);
			memset(v, 0, sizeof v);
			return true;
		}
	}
	memset(v, 0, sizeof v);
	return false;
}

// One batch: the system record (when it is new) and a set or remove per item
static uint8_t recs[P25_KMM_ITEMS_MAX][REC_MAX];
static uint8_t sys_rec[CODEPLUG_SYS_HDR];

static void apply(const p25_key_item_t *items, int n, uint8_t *status)
{
	codeplug_kv_op_t ops[P25_KMM_ITEMS_MAX + 1];
	int nops = 0;
	uint8_t free_n;
	uint8_t system = key_system(&free_n);
	for (int i = 0; i < n; i++) {
		status[i] = P25_KMM_ST_OK;
	}
	if (system == CODEPLUG_SYSTEM_NONE) {
		// The first key: the system that holds them, named so the user sees what it is. No identity; transmit
		// allowed, so a channel keyed from it can transmit (p25-codeplug.md 2.4)
		if (free_n == CODEPLUG_SYSTEM_NONE) {
			memset(status, P25_KMM_ST_NO_MEMORY, (size_t)n);
			return;
		}
		system = free_n;
		memset(sys_rec, 0, sizeof sys_rec);
		sys_rec[0] = P25_KEY_SYSTYPE;
		sys_rec[1] = CODEPLUG_SYS_TX;
		memset(&sys_rec[12], 0xFF, CODEPLUG_NAME_LEN);
		memcpy(&sys_rec[12], SYSTEM_NAME, sizeof SYSTEM_NAME - 1u);
		ops[nops++] = (codeplug_kv_op_t){ (uint16_t)(CODEPLUG_KEY_SYSTEM + system), sizeof sys_rec, sys_rec };
	}

	// Which slots are taken, and where each item's keyset and SLN already is
	uint8_t used[TRAFFIC_MAX / 8u] = { 0 };
	int slot[P25_KMM_ITEMS_MAX];
	for (int i = 0; i < n; i++) {
		slot[i] = -1;
	}
	{
		codeplug_kv_cursor_t c;
		uint16_t k;
		uint8_t v[REC_MAX];
		int len;
		codeplug_kv_begin(&c, CODEPLUG_KEY_TRAFFIC, (uint16_t)(CODEPLUG_KEY_TRAFFIC + TRAFFIC_MAX - 1u));
		while ((len = codeplug_kv_next(&c, &k, v, sizeof v)) >= 0) {
			unsigned s = k - CODEPLUG_KEY_TRAFFIC;
			used[s / 8u] |= (uint8_t)(1u << (s % 8u));
			if (len < (int)P25_KEY_REC_HDR || v[0] != system) {
				continue;
			}
			for (int i = 0; i < n; i++) {
				if (slot[i] < 0 && v[5] == items[i].keyset && rd16le(&v[6]) == items[i].sln) {
					slot[i] = (int)s;
				}
			}
		}
		memset(v, 0, sizeof v);
	}

	for (int i = 0; i < n; i++) {
		const p25_key_item_t *it = &items[i];
		if (it->erase) {
			if (slot[i] < 0) {
				status[i] = P25_KMM_ST_NO_ITEM;
				continue;
			}
			ops[nops++] = (codeplug_kv_op_t){ (uint16_t)(CODEPLUG_KEY_TRAFFIC + slot[i]), CODEPLUG_KV_REMOVE, NULL };
			continue;
		}
		if (slot[i] < 0) {
			for (unsigned s = 0; s < TRAFFIC_MAX; s++) {
				if ((used[s / 8u] & (1u << (s % 8u))) == 0u) {
					used[s / 8u] |= (uint8_t)(1u << (s % 8u));
					slot[i] = (int)s;
					break;
				}
			}
			if (slot[i] < 0) {
				status[i] = P25_KMM_ST_NO_MEMORY;
				continue;
			}
		}
		uint8_t *r = recs[i];
		r[0] = system;
		r[1] = it->alg;
		wr16le(&r[2], it->key_id);
		r[4] = it->kek ? P25_KEY_FLAG_KEK : 0u;
		r[5] = it->keyset;
		wr16le(&r[6], it->sln);
		memcpy(&r[P25_KEY_REC_HDR], it->key, it->len);
		ops[nops++] = (codeplug_kv_op_t){ (uint16_t)(CODEPLUG_KEY_TRAFFIC + slot[i]),
						  (uint16_t)(P25_KEY_REC_HDR + it->len), r };
	}
	bool ok = nops == 0 || codeplug_kv_write(ops, (uint8_t)nops);
	memset(recs, 0, sizeof recs);
	if (!ok) {
		for (int i = 0; i < n; i++) {
			if (status[i] == P25_KMM_ST_OK) {
				status[i] = P25_KMM_ST_NOT_DONE;
			}
		}
	}
}

static bool zeroize(void)
{
	uint8_t system = key_system(NULL);
	if (system == CODEPLUG_SYSTEM_NONE) {
		return true;
	}
	// In batches: the family can hold more keys than one batch names
	for (;;) {
		codeplug_kv_op_t ops[32];
		uint8_t n = 0;
		uint8_t v[REC_MAX];
		int at = -1;
		while (n < 32u && next_key(system, &at, v) >= 0) {
			ops[n++] = (codeplug_kv_op_t){ (uint16_t)(CODEPLUG_KEY_TRAFFIC + at), CODEPLUG_KV_REMOVE, NULL };
		}
		memset(v, 0, sizeof v);
		if (n == 0u) {
			return true;
		}
		if (!codeplug_kv_write(ops, n)) {
			return false;
		}
	}
}

static p25_keystore_t store = { .apply = apply, .key_at = key_at, .zeroize = zeroize, .rsi = 0xFFFFFFu,
				.kmf_rsi = 0xFFFFFFu, .mnp = 0 };

const p25_keystore_t *p25_keystore(void)
{
	// The radio-wide P25 unit ID stands in for the RSI until the codeplug holds one of its own
	uint8_t b[4];
	store.rsi = 0xFFFFFFu;
	if (codeplug_mode_settings(CODEPLUG_KIND_P25, b, sizeof b) >= 3) {
		uint32_t id = (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16);
		if (id != 0u) {
			store.rsi = id;
		}
	}
	return &store;
}

int p25_keystore_kek(uint16_t sln, uint8_t *key, uint8_t cap, uint8_t *alg, uint16_t *key_id)
{
	uint8_t system = key_system(NULL);
	uint8_t v[REC_MAX];
	int at = -1, len;
	if (system == CODEPLUG_SYSTEM_NONE) {
		return -1;
	}
	while ((len = next_key(system, &at, v)) >= 0) {
		if ((v[4] & P25_KEY_FLAG_KEK) == 0u || (sln != 0u && rd16le(&v[6]) != sln)) {
			continue;
		}
		int klen = len - (int)P25_KEY_REC_HDR;
		memcpy(key, &v[P25_KEY_REC_HDR], (size_t)(klen < (int)cap ? klen : (int)cap));
		*alg = v[1];
		*key_id = rd16le(&v[2]);
		memset(v, 0, sizeof v);
		return klen;
	}
	memset(v, 0, sizeof v);
	return -1;
}

int p25_keystore_tek(uint8_t alg, uint16_t key_id, uint8_t *key, uint8_t cap)
{
	uint8_t system = key_system(NULL);
	uint8_t v[REC_MAX];
	int at = -1, len, found = -1;
	if (system == CODEPLUG_SYSTEM_NONE) {
		return -1;
	}
	while ((len = next_key(system, &at, v)) >= 0) {
		if ((v[4] & P25_KEY_FLAG_KEK) != 0u || v[1] != alg || rd16le(&v[2]) != key_id) {
			continue;
		}
		found = len - (int)P25_KEY_REC_HDR;
		memcpy(key, &v[P25_KEY_REC_HDR], (size_t)(found < (int)cap ? found : (int)cap));
		break;
	}
	memset(v, 0, sizeof v);
	return found;
}

void p25_keystore_counts(int *teks, int *keks)
{
	p25_key_info_t k;
	*teks = 0;
	*keks = 0;
	for (int i = 0; key_at(i, &k); i++) {
		if (k.kek) {
			(*keks)++;
		} else {
			(*teks)++;
		}
	}
}
#endif
