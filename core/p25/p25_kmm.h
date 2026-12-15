// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 manual rekeying, the radio's (MR's) side: key management messages (KMMs) from a key fill device carried over UDP
// (the data link independent transport), docs/spec/p25-keyload.md. One datagram in, at most one reply out. No RTOS
// calls and no storage here: the keys go through a p25_keystore_t, so the host tests run the engine as it is
#ifndef RFOUNDRY_P25_KMM_H
#define RFOUNDRY_P25_KMM_H

#include <stdint.h>
#include <stdbool.h>

#define P25_DLI_PORT		49644u	// UDP port the radio listens on and answers from
#define P25_DLI_PREAMBLE	14u	// version, MFID, ALGID, key ID (2), MI (9)
#define P25_KMM_HDR		10u	// message ID, length (2), format, destination RSI (3), source RSI (3)
#define P25_KMM_KEY_MAX		32u	// the longest key loaded: AES-256
#define P25_KMM_ITEMS_MAX	16u	// key items one Modify Key Command may carry

// Message IDs
#define P25_KMM_INVENTORY_CMD	0x0Du
#define P25_KMM_INVENTORY_RSP	0x0Eu
#define P25_KMM_MODIFY_KEY	0x13u
#define P25_KMM_NAK		0x16u
#define P25_KMM_REKEY_ACK	0x1Du
#define P25_KMM_ZEROIZE_CMD	0x21u
#define P25_KMM_ZEROIZE_RSP	0x22u
#define P25_KMM_SESSION		0x31u

// Inventory types
#define P25_INV_ACTIVE_KSET	0x02u
#define P25_INV_RSI_ITEMS	0x0Bu
#define P25_INV_KSET_TAGGING	0xF9u
#define P25_INV_ACTIVE_KEYS	0xFDu
#define P25_INV_MNP		0xFEu
#define P25_INV_KMF_RSI		0xFFu

// Operation status, in a Rekey Acknowledgment's key status and a Negative Acknowledgment
#define P25_KMM_ST_OK		0x00u
#define P25_KMM_ST_NOT_DONE	0x01u
#define P25_KMM_ST_NO_ITEM	0x02u
#define P25_KMM_ST_BAD_MSG_ID	0x03u
#define P25_KMM_ST_NO_MEMORY	0x05u
#define P25_KMM_ST_NO_DECRYPT	0x06u	// the keys came encrypted under a KEK: not supported
#define P25_KMM_ST_BAD_KEY_ID	0x08u
#define P25_KMM_ST_BAD_ALG_ID	0x09u
#define P25_KMM_ST_BAD_MFID	0x0Au

#define P25_ALGID_CLEAR_KMM	0x80u	// a KMM's decryption algorithm: the keys are in the clear

#define P25_KEYSET_KEK		0xFFu	// the keyset KEKs go in when the fill device names no keyset

// A key as the store sees it. The key's octets are in key[0..len-1]; an erase carries none
typedef struct {
	uint8_t keyset;
	uint8_t alg;
	uint16_t sln;		// storage location number (CKR): 0xF000-0xFFFF by convention for KEKs
	uint16_t key_id;
	bool kek;		// a key encryption key (a UKEK when the KMF gives it to one radio)
	bool erase;		// erase the key at keyset/sln instead of loading one
	uint8_t len;
	uint8_t key[P25_KMM_KEY_MAX];
} p25_key_item_t;

// What a key list shows: never the key itself
typedef struct {
	uint8_t keyset;
	uint8_t alg;
	uint16_t sln;
	uint16_t key_id;
	bool kek;
} p25_key_info_t;

typedef struct {
	// Load or erase n items as one change: a key replaces the one at the same keyset and SLN. One P25_KMM_ST_* per
	// item into status
	void (*apply)(const p25_key_item_t *items, int n, uint8_t *status);
	// The index-th key held (0 first): false past the last
	bool (*key_at)(int index, p25_key_info_t *out);
	// Erase every key: false when the store couldn't
	bool (*zeroize)(void);
	uint32_t rsi;		// this radio's individual RSI (24 bits)
	uint32_t kmf_rsi;	// its KMF's RSI
	uint16_t mnp;		// message number period
} p25_keystore_t;

typedef struct {
	uint32_t datagrams;	// datagrams handled
	uint32_t bad;		// dropped: too short, unknown preamble version, length that doesn't add up
	uint32_t sessions;	// key fill sessions begun
	uint32_t keys_loaded;	// key items stored
	uint32_t keys_erased;
	uint32_t refused;	// key items or commands answered with a status other than OK
	uint32_t zeroized;
} p25_kmm_stats_t;

// One datagram from the fill device in in[0..len-1]: the reply into out (at most cap octets). The reply's length,
// 0 for none
int p25_kmm_dli(const p25_keystore_t *ks, const uint8_t *in, int len, uint8_t *out, int cap);
const p25_kmm_stats_t *p25_kmm_stats(void);
void p25_kmm_reset_stats(void);

#endif
