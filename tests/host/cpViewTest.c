// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The debug link's capplus view section (core/debuglink/debuglink_view_capplus.c), Capacity Plus and Connect Plus: it
// fits one GET_VIEW reply with every field at its widest, so no key is cut off by truncated=1 (docs/spec/debuglink.md 3.7).
#include <stdio.h>
#include <string.h>
#include "debuglink/debuglink.h"
#include "debuglink/dl_frame.h"
#include "radio/radio_capplus.h"

static int failures;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

#if CONFIG_DMR_CAPPLUS
static radio_cp_view_t wide;

void radio_cp_view(radio_cp_view_t *out)
{
	*out = wide;
}
#endif

int main(void)
{
	static char text[DL_REPLY_MAX];
	dl_text_t t;

#if CONFIG_DMR_CAPPLUS
	// Every field at its widest: counters and IDs all ones, the names their longest. A bool holding 0xFF is undefined
	memset(&wide, 0xFF, sizeof wide);
	wide.b.on = wide.b.unavail = wide.b.no_system = wide.b.call_group = true;
	wide.confirmed = true;
	wide.call.group = wide.call.emergency = wide.call.privacy = wide.call.voice = true;
	wide.b.state = 3;
	wide.b.other = 5;	// network
	wide.b.kind = 2;	// connect_plus
	wide.network = wide.other_net = 0xFFF;	// 12 bits
	wide.grant.src = wide.grant.dst = 0xFFFFFF;	// 24 bits
	wide.grant.lcn = 15;
	wide.grant.slot = 2;
#endif
	// As cmd_get_view formats it: the room after status, uptime and next, less the truncation mark's
	dl_text_init(&t, text, DL_REPLY_MAX - 6u - 16u);
	debuglink_view_capplus(&t);
	text[t.len] = '\0';
	CHECK(!t.full);
#if CONFIG_DMR_CAPPLUS
	CHECK(strstr(text, "cp.built=1\n") != NULL && strstr(text, "cp.slc_fed=") != NULL);
	CHECK(strstr(text, "cp.other=network\n") != NULL && strstr(text, "cp.state=follow\n") != NULL);
	CHECK(strstr(text, "cp.kind=connect_plus\n") != NULL && strstr(text, "cp.grant=16777215,16777215,15,2,255\n") != NULL);
#else
	CHECK(strcmp(text, "cp.built=0\n") == 0);
#endif
	printf("cpViewTest: %u bytes, %d failures\n", (unsigned)t.len, failures);
	return failures ? 1 : 0;
}
