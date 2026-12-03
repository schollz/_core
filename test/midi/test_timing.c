#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#define CORE_MIDI_TRANSPORT 1
#define MIDI_RESET_EVERY_BEAT 16
#define MIDI_CLOCK_MULTIPLIER 2
#define MIDI_DELTA_COUNT_MAX 32
static uint32_t wall_time,midi_usb_timing_us,midi_timing_count,midi_last_time,
                midi_delta_sum,midi_delta_count,last_soft_sync;
static bool midi_usb_timing_active;
static int clock_in_beat_total,midi_bpm_detect[7];
static uint8_t midi_bpm_detect_i;
static const uint8_t midi_timing_modulus=24;
static struct { int bpm_tempo; } state,*sf=&state;
static uint32_t time_us_32(void) {return wall_time;}
static void clock_in_do_update_at(uint32_t time) {last_soft_sync=time;}
#include "timing_under_test.h"
int main(void) {
  wall_time=999999;midi_usb_timing_active=true;midi_usb_timing_us=2000;
  midi_timing_count=11;midi_timing();
  assert(last_soft_sync==2000 && midi_last_time==2000);
  midi_usb_timing_active=false;wall_time=3000;midi_timing_count=11;midi_timing();
  assert(last_soft_sync==3000 && midi_last_time==3000);
  midi_last_time=midi_delta_count=midi_delta_sum=midi_timing_count=0;
  midi_usb_timing_active=true;state.bpm_tempo=170;
  for(unsigned i=0;i<7;++i)midi_bpm_detect[i]=120;
  // Dispatch is batched at one wall time; captured packet time remains musical.
  wall_time=50000000;
  for(unsigned i=0;i<256;++i) {midi_usb_timing_us=1000+i*20833;midi_timing();}
  assert(state.bpm_tempo==120);
  midi_last_time=midi_usb_timing_us=42;midi_delta_count=31;midi_delta_sum=0;
  midi_timing();assert(state.bpm_tempo==120 && midi_delta_count==0);
  midi_last_time=0xffffff00;midi_usb_timing_us=0x500;midi_timing();
  assert(midi_delta_sum==1536 && midi_delta_count==1);
  puts("PASS: captured clock/soft-sync time, unchanged estimator, one-wire time adapter, batching and rollover");
}
