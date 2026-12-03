// Copyright 2026 Zack Scholl. SPDX-License-Identifier: GPL-3.0-only
#ifndef CORE_MIDI_H
#define CORE_MIDI_H
#include <stdbool.h>
#include <stdint.h>
#ifndef CORE_MIDI_TRANSPORT
#define CORE_MIDI_TRANSPORT 0
#endif
typedef struct {
  uint8_t packet[4];
  uint32_t received_us, session;
} core_midi_event;
typedef struct { uint32_t session, generation; } core_midi_tx_state;
typedef struct {
  uint32_t services, max_service_us, max_service_gap_us, tx_packets, rx_packets,
           rejected, expired_clocks, recoveries, rx_high_water, tx_high_water,
           realtime_high_water, max_dispatch_us, max_clock_residence_us,
           sessions, init_failures, oversized, foreground_stalls;
} core_midi_stats_t;
#if CORE_MIDI_TRANSPORT
extern volatile core_midi_stats_t core_midi_stats;
bool core_midi_init(void);
bool core_midi_ready(void);
bool core_midi_active(void);
// Snapshot before enqueue: a later invalidation must not validate old data.
core_midi_tx_state core_midi_channel_state(uint8_t channel);
bool core_midi_send(const uint8_t *bytes, uint32_t count);
bool core_midi_sysex(const uint8_t *payload, uint32_t count);
bool core_midi_receive(core_midi_event *event);
void core_midi_record_dispatch(uint32_t received_us);
// Test-only foreground stall, set through SWD. USB continues servicing.
void core_midi_foreground_checkpoint(void);
#if SEEK_DIAGNOSTICS
extern volatile uint32_t core_midi_test_pause_tx_us, core_midi_test_tx_paused;
extern volatile uint32_t core_midi_test_pause_realtime_us, core_midi_test_realtime_paused;
extern volatile uint32_t core_midi_test_reconnect_us, core_midi_test_reconnecting;
// Synthetic packet injection is diagnostic evidence, not USB wire evidence.
bool core_midi_test_receive(const uint8_t packet[4]);
#endif
#else
static inline bool core_midi_active(void) { return false; }
static inline void core_midi_foreground_checkpoint(void) {}
#endif
#endif
