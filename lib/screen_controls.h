// Copyright 2026 Zack Scholl, GPLv3.0
#ifndef ZEPTOCORE_SCREEN_CONTROLS_H
#define ZEPTOCORE_SCREEN_CONTROLS_H
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

enum { SCREEN_KNOB_LABEL_BYTES = 17 };
typedef struct {
  // First held modifier, using the same A/B/C/D precedence as knob handling.
  unsigned modifier; // 0 none, 1 A, 2 B, 3 C, 4 D
  uint16_t volume_percent, cutoff_hz, stretch_q8;
  uint16_t sequence_length, pitch_ratio_x100, bpm;
  bool sequence_auto, filter_bypass, highpass;
  uint16_t sample, tunnel_permille, quantization;
  uint16_t jump_percent, effects_percent, rune;
} screen_controls;

static inline bool screen_controls_format(const screen_controls *s,
                                         char labels[3][SCREEN_KNOB_LABEL_BYTES]) {
  if (!s->modifier || s->modifier > 4) return false;
  switch (s->modifier) {
  case 1:
    snprintf(labels[0], SCREEN_KNOB_LABEL_BYTES, "VOL %u%%", s->volume_percent);
    if (s->filter_bypass)
      snprintf(labels[1], SCREEN_KNOB_LABEL_BYTES, "%s OFF", s->highpass ? "HPF" : "LPF");
    else if (s->cutoff_hz >= 1000) {
      unsigned tenth = (s->cutoff_hz + 50) / 100;
      snprintf(labels[1], SCREEN_KNOB_LABEL_BYTES, "%s %u.%ukHz",
               s->highpass ? "HPF" : "LPF", tenth / 10, tenth % 10);
    } else
      snprintf(labels[1], SCREEN_KNOB_LABEL_BYTES, "%s %uHz",
               s->highpass ? "HPF" : "LPF", s->cutoff_hz);
    {
      unsigned tenth = (s->stretch_q8 * 10 + 128) / 256;
      snprintf(labels[2], SCREEN_KNOB_LABEL_BYTES, "STRETCH %u.%ux", tenth / 10, tenth % 10);
    }
    break;
  case 2:
    if (s->sequence_auto || !s->sequence_length)
      snprintf(labels[0], SCREEN_KNOB_LABEL_BYTES, "SEQ %s", s->sequence_auto ? "AUTO" : "OFF");
    else snprintf(labels[0], SCREEN_KNOB_LABEL_BYTES, "SEQ %u", s->sequence_length);
    snprintf(labels[1], SCREEN_KNOB_LABEL_BYTES, "PITCH %u.%02ux",
             s->pitch_ratio_x100 / 100, s->pitch_ratio_x100 % 100);
    snprintf(labels[2], SCREEN_KNOB_LABEL_BYTES, "TEMPO %u", s->bpm);
    break;
  case 3:
    snprintf(labels[0], SCREEN_KNOB_LABEL_BYTES, "SAMPLE %02u", s->sample);
    snprintf(labels[1], SCREEN_KNOB_LABEL_BYTES, "TUNNEL %u%%", (s->tunnel_permille + 5) / 10);
    {
      // The sequencer runs 192 ticks per quarter note, 768 per whole note.
      unsigned a = s->quantization, b = 768;
      while (a) { unsigned remainder = b % a; b = a; a = remainder; }
      if (s->quantization)
        snprintf(labels[2], SCREEN_KNOB_LABEL_BYTES, "QUANT %u/%u", s->quantization / b, 768 / b);
      else snprintf(labels[2], SCREEN_KNOB_LABEL_BYTES, "QUANT OFF");
    }
    break;
  case 4:
    snprintf(labels[0], SCREEN_KNOB_LABEL_BYTES, "JUMP %u%%", s->jump_percent);
    snprintf(labels[1], SCREEN_KNOB_LABEL_BYTES, "EFFECTS %u%%", s->effects_percent);
    snprintf(labels[2], SCREEN_KNOB_LABEL_BYTES, "RUNE %u", s->rune);
    break;
  }
  return true;
}
#endif
