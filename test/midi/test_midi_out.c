// Cache behavior exercised through the production transport and USB service.
#define CORE_MIDI_TRANSPORT 1
#define CORE_MIDI_HOST_TEST 1
#include <stdio.h>
#include <stdlib.h>
#include "../../lib/core_midi.c"
#include "../../lib/midi_out.h"

static void drain_output(void) {
  for (unsigned i = 0; i < 64 && (tail != head || recover_channels); ++i) {
    test_now += 500;
    service();
  }
  assert(tail == head && !recover_channels);
}
static unsigned cc_count(unsigned channel, unsigned cc, unsigned value) {
  unsigned count = 0;
  for (unsigned i = 0; i < output_count; ++i)
    count += output[i][1] == (0xb0 | channel) &&
             output[i][2] == cc && output[i][3] == value;
  return count;
}
static void overflow(unsigned channel) {
  while (head - tail < NORMAL)
    assert(core_midi_send((uint8_t[]){0x90 | channel, 60, 100}, 3));
  assert(!core_midi_send((uint8_t[]){0x80 | channel, 60, 0}, 3));
}
static void recover_after_send(void) { overflow(0); drain_output(); }
static void arm_recovery(void) { on_unlock = recover_after_send; }
int main(void) {
  core_midi_init(); session(true);
  MidiOut *sender = MidiOut_malloc(0, false);
  MidiOut_cc(sender, 7, 64);
  overflow(0);
  drain_output();
  assert(cc_count(0, 7, 64) == 0 && cc_count(0, 123, 0) == 1);
  MidiOut_cc(sender, 7, 64);
  drain_output();
  assert(cc_count(0, 7, 64) == 1);
  MidiOut_cc(sender, 7, 64);
  drain_output();
  assert(cc_count(0, 7, 64) == 1);
  // A different channel's recovery leaves this sender's cache valid.
  overflow(1); drain_output();
  MidiOut_cc(sender, 7, 64); drain_output();
  assert(cc_count(0, 7, 64) == 1);
  // All producers on the recovered channel must invalidate independently.
  MidiOut *peer = MidiOut_malloc(0, false);
  MidiOut_cc(peer, 8, 63); drain_output();
  overflow(0);
  MidiOut_cc(sender, 7, 64); // Rejected while recovery is pending.
  drain_output();
  assert(cc_count(0, 7, 64) == 1);
  MidiOut_cc(sender, 7, 64); MidiOut_cc(peer, 8, 63); drain_output();
  assert(cc_count(0, 7, 64) == 2 && cc_count(0, 8, 63) == 2);
  // An eight-bit generation would alias the sender's old stamp here.
  for (unsigned i = 0; i < 256; ++i) { overflow(0); drain_output(); }
  MidiOut_cc(sender, 7, 64); drain_output();
  assert(cc_count(0, 7, 64) == 3);
  // USB transition after acceptance discards the queue and invalidates cache.
  MidiOut_cc(sender, 9, 62);
  session(false); session(true); drain_output();
  assert(cc_count(0, 9, 62) == 0);
  MidiOut_cc(sender, 9, 62); drain_output();
  assert(cc_count(0, 9, 62) == 1);
  // Recovery preempts after acceptance but before MidiOut updates its cache.
  on_unlock = arm_recovery;
  MidiOut_cc(sender, 10, 61);
  assert(cc_count(0, 10, 61) == 0);
  MidiOut_cc(sender, 10, 61); drain_output();
  assert(cc_count(0, 10, 61) == 1);
  sender->channel = 2;
  MidiOut_cc(sender, 10, 61); drain_output();
  assert(cc_count(2, 10, 61) == 1);
  MidiOut_free(peer);
  MidiOut_free(sender);
  puts("PASS: CC recovery, rejection/retry, session/channel isolation, 256 recoveries and cache publication race");
}
