// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors

#include "fec/rx_seen.h"

// The hash is h x 31 + octet: 31 is odd, so two messages that differ in one octet never hash the same. One that hashes
// to 0 matches an empty entry, as likely as any other collision. size is a power of two
static bool seen(uint16_t *t, uint8_t *at, uint8_t size, const uint8_t *d, uint8_t n)
{
	uint16_t h = 1;
	while (n--) {
		h = (uint16_t)(h * 31u + *d++);
	}
	for (uint8_t i = 0; i < size; i++) {
		if (t[i] == h) {
			return true;
		}
	}
	t[(*at)++ & (size - 1u)] = h;
	return false;
}

bool rx_seen(rx_seen_t *s, const uint8_t *d, uint8_t n)
{
	return seen(s->h, &s->at, RX_SEEN_N, d, n);
}

bool rx_seen_deep(rx_seen_deep_t *s, const uint8_t *d, uint8_t n)
{
	return seen(s->h, &s->at, RX_SEEN_DEEP_N, d, n);
}
