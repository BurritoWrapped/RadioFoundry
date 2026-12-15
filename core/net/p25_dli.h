// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// P25 key loading over the USB network link (CONFIG_P25_KEYLOAD, docs/spec/p25-keyload.md): the radio answers a key
// fill program's key management messages on UDP port P25_DLI_PORT. Runs in the host link task (core/net/net.c)
#ifndef RFOUNDRY_P25_DLI_H
#define RFOUNDRY_P25_DLI_H

#include "debuglink/dl_fmt.h"

void p25_dli_start(void);
// p25_keyload.* counters, key=value lines (the debug link's net view). Never a key
void p25_dli_view(dl_text_t *t);

#endif
