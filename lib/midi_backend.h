// Copyright 2026 Zack Scholl. SPDX-License-Identifier: GPL-3.0-only
#ifndef MIDI_BACKEND_H
#define MIDI_BACKEND_H
#include <string.h>
#include "core_midi.h"
#include "visualizer_telemetry.h"

static inline bool midi_backend_ready(void) {
#if CORE_MIDI_TRANSPORT
  return core_midi_ready();
#else
  return tud_ready();
#endif
}

// Queued transport reports acceptance. Legacy MidiOut writes historically
// advance bookkeeping unconditionally; preserve that behavior on other units.
static inline bool midi_backend_write(const uint8_t *bytes, uint32_t count) {
#if CORE_MIDI_TRANSPORT
  return core_midi_send(bytes, count);
#else
  tud_midi_n_stream_write(0, 0, bytes, count);
  return true;
#endif
}

static inline void midi_backend_realtime(uint8_t status) {
#if CORE_MIDI_TRANSPORT
  core_midi_send(&status, 1);
#elif ZV_ENABLED
  zv_realtime_enqueue(status);
#else
  if (midi_backend_ready()) midi_backend_write(&status, 1);
#endif
}

static inline uint32_t midi_backend_sysex(const uint8_t *payload, uint32_t count) {
#if CORE_MIDI_TRANSPORT
  return core_midi_sysex(payload, count) ? count + 2 : 0;
#else
  uint8_t frame[count + 2];
  frame[0] = 0xf0;
  if (count) memcpy(frame + 1, payload, count);
  frame[count + 1] = 0xf7;
  return tud_midi_n_stream_write(0, 0, frame, count + 2);
#endif
}

static inline core_midi_tx_state midi_backend_channel_state(uint8_t channel) {
#if CORE_MIDI_TRANSPORT
  return core_midi_channel_state(channel);
#else
  (void)channel;
  return (core_midi_tx_state){0, 0};
#endif
}
#endif
