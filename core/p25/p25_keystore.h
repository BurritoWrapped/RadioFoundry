// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The P25 keys a fill device loads, kept in the codeplug's traffic key family under a P25 key system (system type 2,
// docs/spec/p25-keyload.md 4). The store p25_kmm_dli takes
#ifndef RFOUNDRY_P25_KEYSTORE_H
#define RFOUNDRY_P25_KEYSTORE_H

#include <stdint.h>
#include <stdbool.h>
#include "p25/p25_kmm.h"

#define P25_KEY_SYSTYPE		2u	// the reserved P25 conventional system type: identity and keys
#define P25_KEY_REC_HDR		8u	// traffic key header (5), keyset, SLN (2, little endian); the key follows
#define P25_KEY_FLAG_KEK	0x10u	// traffic key flags bit 4 (the type's): a key encryption key

// The store, with this radio's RSI read from the codeplug (the P25 unit ID for now)
const p25_keystore_t *p25_keystore(void);

// The KEK at keyset/SLN, or the first KEK held when sln is 0: its octets into key (at most cap), algorithm and key ID
// into *alg and *key_id. The key's length, -1 when there is none
int p25_keystore_kek(uint16_t sln, uint8_t *key, uint8_t cap, uint8_t *alg, uint16_t *key_id);

// The traffic key (never a KEK) with this ALGID and key ID, in any keyset: its octets into key (at most cap), its
// length; -1 when there is none. The call layer's key lookup (p25_key_fn)
int p25_keystore_tek(uint8_t alg, uint16_t key_id, uint8_t *key, uint8_t cap);

// For the debug link: traffic keys and KEKs held (never the keys)
void p25_keystore_counts(int *teks, int *keks);

#endif
