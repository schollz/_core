// Copyright 2026 Zack Scholl, GPLv3.0
#include "zeptocore_screen.h"
#include "midi_dispatch.h"
#include "bank_metadata.h"
#include "ff.h"
#include "screen_waveform_format.h"
#include "st7789.h"
#include "screen_assets.h"
#include "pico/stdlib.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef INCLUDE_MIDI
#include "tusb.h"
#endif

// Cache and RGB565 framebuffer are reserved after the existing DSP sizing.
// Reserve once after the existing DSP sizing. Allocating this cache before
// optional reverb would alter its memory-based comb-count selection.
static uint8_t (*peaks)[SW_COLUMNS];
static uint8_t *scratch; // existing 512-byte foreground metadata workspace
static uint8_t boundary_bits[(ST7789_WIDTH - 16 + 7) / 8];
static FIL waveform_file;
static struct {
  unsigned bank, selected, cursor, stage;
  bool opened, pending, acceptable;
  uint32_t started;
} load;
enum { SNAPSHOT_WORDS = sizeof(screen_snapshot) / sizeof(uint32_t) };
static _Atomic uint32_t revision, snapshot_words[SNAPSHOT_WORDS];
static screen_snapshot frame;
_Static_assert(sizeof(screen_snapshot) == 9 * sizeof(uint32_t), "snapshot word layout");
enum { WAVE_COLUMNS = 288, WAVE_X = 16, WAVE_TOP = 28, WAVE_BOTTOM = 196,
       WAVE_MIDDLE = 112, WAVE_AMPLITUDE = 84, EFFECT_TOP = 44 };
static unsigned boundary_count;
static uint8_t *framebuffer;
static uint8_t heights[WAVE_COLUMNS];
static uint32_t effect_started[16], previous_effects, frame_at, previous_frame_at;
static bool tracking;
static unsigned cached_bank = 16, cached_slot = 16, cached_generation;
static unsigned active_first, active_last, playhead;
static bool enabled, available;
static uint32_t next_frame;
static char title[40], footer[40], tempo[16], transport[24];
static char knob_labels[3][SCREEN_KNOB_LABEL_BYTES];
static bool controls_visible;
static const char *notice = "WAVEFORM UNAVAILABLE";
static void raster_line(unsigned y);
volatile screen_status_t screen_status = {.cache_bank = 16};

void screen_publish(const screen_snapshot *s) {
  uint32_t words[SNAPSHOT_WORDS];
  memcpy(words, s, sizeof words);
  uint32_t serial = atomic_load(&revision);
  atomic_store(&revision, serial + 1);
  for (unsigned n = 0; n < SNAPSHOT_WORDS; ++n) atomic_store(&snapshot_words[n], words[n]);
  atomic_store(&revision, serial + 2);
}
static bool read_snapshot(screen_snapshot *s) {
  uint32_t before = atomic_load(&revision), words[SNAPSHOT_WORDS];
  if (before & 1) return false;
  for (unsigned n = 0; n < SNAPSHOT_WORDS; ++n) words[n] = atomic_load(&snapshot_words[n]);
  if (before != atomic_load(&revision)) return false;
  memcpy(s, words, sizeof words);
  return true;
}
void screen_waveforms_cancel(void) {
  if (load.opened) { f_close(&waveform_file); load.opened = false; }
  load.pending = false;
  screen_status.cache_valid = 0;
  screen_status.cache_bank = 16;
}
void screen_waveforms_begin(unsigned bank, unsigned selected_slot, uint32_t now) {
  screen_waveforms_cancel();
  memset(&load, 0, sizeof load);
  load.bank = bank; load.selected = selected_slot; load.started = now;
  load.pending = bank < 16 && peaks != NULL;
  screen_status.cache_bank = bank;
}
bool screen_waveforms_pending(void) { return load.pending; }
bool screen_waveforms_step(uint32_t now, uint32_t deadline) {
  if (!load.pending) return true;
  // Completion takes precedence over the optional deadline. The final close
  // may finish just before the deadline and the next foreground poll after it.
  if (load.cursor >= 16) {
    load.pending = false;
    screen_status.loading_us = now - load.started;
    return true;
  }
  if ((int32_t)(now - deadline) >= 0) {
    if (load.opened) { f_close(&waveform_file); load.opened = false; }
    load.stage = 0;
    return true;
  }
  // Selected slot first, then the other physical slots in ascending order.
  unsigned slot = load.cursor == 0 ? load.selected : load.cursor - 1;
  if (load.cursor && slot >= load.selected) ++slot;
  int ordinal = metadata_ordinal(load.bank, slot);
  if (ordinal < 0) { ++load.cursor; return false; }
  const SampleInfo *s = banks[load.bank]->sample[ordinal].snd[0];
  if (load.stage == 0) {
    char path[40];
    snprintf(path, sizeof path, "bank%u/%u.0.wav.wfm", load.bank + 1, slot);
    FRESULT result = f_open(&waveform_file, path, FA_READ);
    if (result != FR_OK) {
      if (result == FR_NO_FILE || result == FR_NO_PATH) ++screen_status.missing;
      else ++screen_status.io_errors;
      ++load.cursor;
      return false;
    }
    load.opened = true; load.stage = 1; load.acceptable = false;
  } else if (load.stage == 1) {
    UINT got = 0;
    if (f_size(&waveform_file) == SW_FILE_BYTES &&
        f_read(&waveform_file, scratch, SW_FILE_BYTES, &got) == FR_OK &&
        sw_valid(scratch, got, s->size, 44100u * (s->oversampling + 1),
                 s->num_channels + 1, s->metadata_checksum)) {
      memcpy(peaks[slot], scratch + SW_HEADER_BYTES, SW_COLUMNS);
      load.acceptable = true;
    } else ++screen_status.invalid;
    load.stage = 2;
  } else {
    FRESULT result = f_close(&waveform_file);
    load.opened = false;
    if (result == FR_OK && load.acceptable) {
      screen_status.cache_valid |= 1u << slot;
      ++screen_status.loaded;
    } else if (result != FR_OK) ++screen_status.io_errors;
    ++load.cursor; load.stage = 0;
  }
  return false;
}

void screen_init(void) {
  scratch = metadata_foreground_workspace();
  if (!peaks) peaks = malloc(16 * SW_COLUMNS);
  if (!framebuffer) framebuffer = malloc(ST7789_BUFFER_BYTES);
  if (!peaks || !framebuffer) ++screen_status.cache_no_memory;
  if (!enabled) enabled = st7789_init();
  if (!enabled) ++screen_status.transfers_failed;
}
void screen_boot_startup(unsigned bank, unsigned selected_slot) {
  screen_init();
  uint32_t start = time_us_32();
  screen_waveforms_begin(bank, selected_slot, start);
  while (!screen_waveforms_step(time_us_32(), start + 250000u)) {
#ifdef INCLUDE_MIDI
#if CORE_MIDI_TRANSPORT
    midi_poll_foreground();
#else
    if (tud_inited()) tud_task();
#endif
#endif
  }
}
static unsigned column(uint32_t position, uint32_t size) {
  if (!size) return 0;
  uint32_t x = (uint32_t)((uint64_t)position * WAVE_COLUMNS / size);
  return x > WAVE_COLUMNS ? WAVE_COLUMNS : x;
}
static void pixel(unsigned x, uint8_t level) {
  if (x < ST7789_WIDTH && level > scratch[x]) scratch[x] = level;
}
static void text_row(unsigned y, int x, int top, const char *text, bool small, uint8_t level) {
  unsigned width = small ? 6 : 8, height = small ? 13 : 16;
  if ((int)y < top || (int)y >= top + (int)height) return;
  unsigned dy = y - top;
  for (; *text; ++text, x += width) {
    unsigned ch = (unsigned char)*text;
    if (ch < 32 || ch > 126) ch = '?';
    const uint8_t *glyph = small ? screen_small_font[ch - 32] : screen_font[ch - 32];
    for (unsigned dx = 0; dx < width; ++dx)
      if (x + (int)dx >= 0)
        pixel(x + dx, (glyph[dy * width + dx] * level + 127) / 255);
  }
}
static void raster_line(unsigned y) {
  memset(scratch, 0, ST7789_WIDTH);
  text_row(y, 10, 7, title, false, 196);
  text_row(y, 10, 198, footer, false, 196);
  text_row(y, 310 - (int)strlen(tempo) * 8, 198, tempo, false, 196);
  if (controls_visible) {
    for (unsigned knob = 0; knob < 3; ++knob)
      text_row(y, 10 + knob * 102, 222, knob_labels[knob], true, 196);
  } else text_row(y, 10, 222, transport, true, 119);
  // The JUCE scope uses only small corner brackets, not a surrounding box.
  if ((y >= 26 && y < 35) || (y >= 188 && y <= 196)) {
    pixel(8, 119); pixel(311, 119);
    if (y == 26 || y == 196)
      for (unsigned n = 0; n < 9; ++n) { pixel(8 + n, 119); pixel(311 - n, 119); }
  }
  if (y >= WAVE_TOP && y < WAVE_BOTTOM) {
    // Same 4-column, 5-row glyph order as the native JUCE visualizer.
    for (unsigned i = 0; i < 19; ++i) {
      unsigned left = WAVE_X + (i % 4) * 72 + 27;
      unsigned top = EFFECT_TOP + (i / 4) * 27 + 4;
      bool active = i < 16 && (frame.effects & (1u << i));
      if (y >= top && y < top + 18) {
        const uint8_t *glyph = screen_icons[i] + (y - top) * 18;
        for (unsigned dx = 0; dx < 18; ++dx)
          pixel(left + dx, (glyph[dx] * (active ? 255u : 23u) + 127) / 255);
      }
      if (active && (uint32_t)(frame_at - effect_started[i]) < 650000u &&
          y >= top - 2 && y <= top + 19) {
        pixel(left - 2, 196); pixel(left + 19, 196);
        if (y == top - 2 || y == top + 19)
          for (unsigned dx = 0; dx < 22; ++dx) pixel(left - 2 + dx, 196);
      }
    }
  }
  if (!available) {
    text_row(y, (320 - (int)strlen(notice) * 6) / 2, 106, notice, true, 196);
    return;
  }
  if (y < WAVE_TOP || y >= WAVE_BOTTOM) return;
  for (unsigned x = 0; x < WAVE_COLUMNS; ++x) {
    unsigned h = heights[x];
    if (h && y >= WAVE_MIDDLE - h && y < WAVE_MIDDLE + h) {
      unsigned at = WAVE_X + x;
      if (tracking && x >= active_first && x < active_last) scratch[at] = 255;
      else scratch[at] += ((255u - scratch[at]) * 140u + 127) / 255;
    }
  }
  // Quiet eighth-division ticks replace the previous full-height slice grid.
  for (unsigned tick = 0; tick <= 8; ++tick) {
    unsigned x = tick * WAVE_COLUMNS / 8;
    if (x == WAVE_COLUMNS) --x;
    unsigned length = tick % 2 ? 4 : 7;
    if (y >= WAVE_BOTTOM - length) pixel(WAVE_X + x, 64);
  }
  if (tracking) {
    pixel(WAVE_X + playhead, 255);
    if (playhead) pixel(WAVE_X + playhead - 1, 255);
  }
}
static void rgb_row(unsigned y, uint8_t *dest) {
  raster_line(y);
  for (unsigned x = 0; x < ST7789_WIDTH; ++x) {
    uint16_t color = screen_palette[scratch[x]];
    dest[x * 2] = color >> 8; dest[x * 2 + 1] = color;
  }
}
void screen_boot_message(const char *message) {
  scratch = metadata_foreground_workspace();
  if (!enabled) enabled = st7789_init();
  if (!enabled) { ++screen_status.transfers_failed; return; }
  available = tracking = false;
  controls_visible = false;
  notice = message;
  snprintf(title, sizeof title, "ZEPTOCORE");
  footer[0] = tempo[0] = 0;
  snprintf(transport, sizeof transport, "RP2354B");
  uint8_t line[ST7789_ROW_BYTES];
  for (unsigned y = 0; y < ST7789_HEIGHT; ++y) {
    rgb_row(y, line);
    if (!st7789_submit_rows(y, 1, line)) { ++screen_status.transfers_failed; break; }
    do {
      if (!st7789_poll()) { ++screen_status.transfers_failed; break; }
    } while (st7789_busy());
  }
  notice = "WAVEFORM UNAVAILABLE";
}
static bool drawing_frame;
static unsigned drawing_row;
void screen_service(uint32_t now) {
  if (!enabled) return;
  if (!st7789_poll()) ++screen_status.transfers_failed;
  if (st7789_busy()) return;
  if (framebuffer && peaks) {
    if (!drawing_frame) {
    if ((int32_t)(now - next_frame) < 0) return;
    if (!read_snapshot(&frame)) { ++screen_status.snapshot_misses; return; }
    next_frame = now + 33333u;
    frame_at = now;
    screen_status.frame_interval_us = previous_frame_at ? now - previous_frame_at : 0;
    previous_frame_at = now;
    controls_visible = screen_controls_read(knob_labels);
    tracking = (frame.flags & ZS_VALID) && !(frame.flags & (ZS_STOPPED | ZS_MUTED));
    for (unsigned i = 0; i < 16; ++i)
      if ((frame.effects & (1u << i)) && !(previous_effects & (1u << i)))
        effect_started[i] = now;
    previous_effects = frame.effects;
    available = (frame.flags & ZS_VALID) && frame.bank == screen_status.cache_bank &&
        frame.slot < 16 && (screen_status.cache_valid & (1u << frame.slot)) &&
        frame.generation == metadata_generation() && metadata_ready(frame.bank);
    if (cached_bank != frame.bank || cached_slot != frame.slot ||
        cached_generation != frame.generation ||
        (!boundary_count && (frame.flags & ZS_VALID))) {
      boundary_count = 0;
      memset(boundary_bits, 0, sizeof boundary_bits);
      cached_bank = frame.bank; cached_slot = frame.slot; cached_generation = frame.generation;
      if ((frame.flags & ZS_VALID) && frame.generation == metadata_generation() &&
          metadata_ready(frame.bank)) {
        int ordinal = metadata_ordinal(frame.bank, frame.slot);
        if (ordinal >= 0) {
          const SampleInfo *s = banks[frame.bank]->sample[ordinal].snd[0];
          if (s->slice_start) {
            boundary_count = s->slice_num;
            for (unsigned n = 0; n < s->slice_num; ++n) {
              unsigned x = column(s->slice_start[n], s->size);
              if (x >= WAVE_COLUMNS) x = WAVE_COLUMNS - 1;
              boundary_bits[x / 8] |= (uint8_t)(1u << (x % 8));
            }
          }
        }
      }
    }
    active_first = active_last = 0;
    if (available) {
      int ordinal = metadata_ordinal(frame.bank, frame.slot);
      const SampleInfo *s = ordinal < 0 ? NULL : banks[frame.bank]->sample[ordinal].snd[0];
      if (s && s->slice_start && frame.slice < s->slice_num) {
        active_first = column(s->slice_start[frame.slice], s->size);
        active_last = column(s->slice_stop[frame.slice], s->size);
      }
    }
    playhead = column(frame.phase, frame.size);
    if (playhead >= WAVE_COLUMNS) playhead = WAVE_COLUMNS - 1;
    snprintf(title, sizeof title, "BANK %02u   SAMPLE %02u",
             (unsigned)(frame.bank & 15) + 1, (unsigned)(frame.slot & 15) + 1);
    snprintf(tempo, sizeof tempo, "%u BPM", (unsigned)(frame.bpm & 511));
    snprintf(footer, sizeof footer, "SLICE %02u / %02u", (unsigned)(frame.slice & 255) + 1,
             boundary_count & 255);
    snprintf(transport, sizeof transport, "%s", frame.flags & ZS_STOPPED ? "STOPPED" :
             frame.flags & ZS_MUTED ? "MUTED" : frame.flags & ZS_FORWARD ? "FORWARD" : "REVERSE");
    for (unsigned x = 0; x < WAVE_COLUMNS; ++x) {
      unsigned first = x * SW_COLUMNS / WAVE_COLUMNS;
      unsigned last = ((x + 1) * SW_COLUMNS + WAVE_COLUMNS - 1) / WAVE_COLUMNS;
      unsigned peak = 0;
      if (available)
        for (unsigned bin = first; bin < last; ++bin)
          if (peaks[frame.slot][bin] > peak) peak = peaks[frame.slot][bin];
      heights[x] = (peak * WAVE_AMPLITUDE + 127) / 255;
    }
    drawing_frame=true;
    drawing_row=0;
    screen_status.render_us=0;
    }
    midi_poll_foreground();
    uint32_t started = time_us_32();
    unsigned limit=drawing_row+8;
    if(limit>ST7789_HEIGHT)limit=ST7789_HEIGHT;
    for (; drawing_row < limit; ++drawing_row)
      rgb_row(drawing_row, framebuffer + drawing_row * ST7789_ROW_BYTES);
    screen_status.render_us += time_us_32() - started;
    if(drawing_row<ST7789_HEIGHT)return;
    drawing_frame=false;
    if (screen_status.render_us > screen_status.maximum_render_us)
      screen_status.maximum_render_us = screen_status.render_us;
    if (!st7789_submit_rows(0, ST7789_HEIGHT, framebuffer)) {
      ++screen_status.transfers_failed; return;
    }
    ++screen_status.frames;
  }
}
