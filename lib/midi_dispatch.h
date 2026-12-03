// Copyright 2026 Zack Scholl. SPDX-License-Identifier: GPL-3.0-only
#ifndef MIDI_DISPATCH_H
#define MIDI_DISPATCH_H
#include "core_midi.h"
// Application checkpoint: callbacks, command parsing and visualizer service.
#if CORE_MIDI_TRANSPORT
void midi_poll_foreground(void);
#if SEEK_DIAGNOSTICS
typedef struct {
  uint32_t command, status, stage, executions, polls, dispatch_attempts, max_poll_us,
           poll_total_us, stale_completions, session_resets;
} midi_test_t;
extern volatile midi_test_t midi_test;
#endif
#else
static inline void midi_poll_foreground(void) {}
#endif
#endif
