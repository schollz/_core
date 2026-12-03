// Production RX queue, parser and foreground checkpoint in one executable.
#define CORE_MIDI_TRANSPORT 1
#define CORE_MIDI_HOST_TEST 1
#define INCLUDE_ZEPTOCORE 1
#define INCLUDE_MIDI 1
#define ZEPTOCORE_VISUALIZER 1
#define ZV_HOST_TEST 1
#include <stdio.h>
#include "../../lib/core_midi.c"
typedef void (*callback_int_int)(int, int);
typedef void (*callback_int)(int);
typedef void (*callback_void)(void);
typedef void (*callback_uint8_uint8_uint8)(uint8_t, uint8_t, uint8_t);
static bool usb_midi_present;
static unsigned notes, commands, attempts, visualizer_calls, callback_us;
static uint32_t time_us_32(void) { return test_now; }
static void sleep_ms(unsigned ms) { (void)ms; assert(false); }
static void reset_usb_boot(unsigned a, unsigned b) { (void)a; (void)b; assert(false); }
#include "midi_comm.h"
#undef printf
#include <stdlib.h>
#include "midi_out.h"
static void midi_comm_callback_fn(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
  (void)a; (void)b; (void)c; (void)d; ++commands;
}
static void midi_note_on(int note, int velocity) {
  (void)note; (void)velocity; ++notes; test_now += callback_us;
}
static void midi_note_off(int note) { (void)note; }
static void midi_start(void) {}
static void midi_continue(void) {}
static void midi_stop(void) {}
static void midi_timing(void) {}
static void midi_control_change(uint8_t a, uint8_t b, uint8_t c) { (void)a; (void)b; (void)c; }
void zv_service(uint32_t now, bool ready, bool (*write)(const uint8_t[4])) {
  (void)now; (void)ready; (void)write; ++visualizer_calls;
}
#define midi_comm_task(...) (attempts++, midi_comm_task(__VA_ARGS__))
#include "foreground_under_test.h"
#undef midi_comm_task

static void queue(uint8_t cin, uint8_t a, uint8_t b, uint8_t c) {
  assert(input_head < 4096);
  memcpy(input[input_head++], (uint8_t[]){cin, a, b, c}, 4);
}
static void prefix(void) {
  static const uint8_t bytes[] = "\xf0" "core_cmd=1,key,49";
  _Static_assert((sizeof bytes - 1) % 3 == 0, "whole continuation packets");
  for (unsigned i = 0; i < sizeof bytes - 1; i += 3)
    queue(4, bytes[i], bytes[i + 1], bytes[i + 2]);
  service(); midi_poll_foreground();
  assert(midi_command_active && commands == 0);
}
int main(void) {
  core_midi_init(); session(true);
  midi_poll_foreground(); assert(attempts == 0 && visualizer_calls == 0);
  midi_dispatch_ready = true;
  midi_poll_foreground(); assert(attempts == 1 && visualizer_calls == 1);
  attempts = 0;
  queue(0x19, 0x90, 60, 100); // Undeclared cable still consumes an event.
  queue(0, 0, 0, 0);
  queue(9, 0x80, 60, 100); // CIN/status mismatch.
  queue(9, 0x91, 60, 100); // Another receive channel.
  queue(9, 0x90, 60, 100);
  service(); midi_poll_foreground(); assert(attempts == 6 && notes == 1);
  attempts = 0;
  for (unsigned i = 0; i < 40; ++i) queue(9, 0x90, 60, 100);
  service(); service(); midi_poll_foreground();
  assert(attempts == 32 && notes == 33 && rx_head - rx_tail == 8);
  attempts = 0; midi_poll_foreground(); assert(attempts == 9 && notes == 41);
  for (unsigned i = 0; i < 10; ++i) queue(9, 0x90, 60, 100);
  service(); attempts = 0; callback_us = 100;
  test_now = UINT32_MAX - 200;
  midi_poll_foreground(); assert(attempts == 5 && rx_head - rx_tail == 5);
  callback_us = 0; midi_poll_foreground(); assert(rx_head == rx_tail);
  for (unsigned scenario = 0; scenario < 3; ++scenario) {
    prefix();
    if (scenario == 1) {
      suspended = true; tud_suspend_cb(false);
      suspended = false; tud_resume_cb();
    } else {
      for (unsigned i = 0; i <= scenario; ++i) {
        mounted = false; tud_umount_cb();
        mounted = true; tud_mount_cb();
      }
    }
    queue(5, 0xf7, 0, 0); service(); midi_poll_foreground();
    assert(commands == 0 && !midi_command_active);
  }
  // Realtime within the same session preserves a partial command.
  prefix(); queue(15, 0xf8, 0, 0); queue(5, 0xf7, 0, 0);
  service(); midi_poll_foreground(); assert(commands == 1);
  // Fresh commands still produce complete responses through the TX service.
  static const uint8_t hello[] = "\xf0" "core_cmd=1,hello\xf7";
  for (unsigned i = 0; i < sizeof hello - 1;) {
    unsigned left = sizeof hello - 1 - i, n = left < 3 ? left : 3;
    queue(left <= 3 ? 4 + n : 4, hello[i], n > 1 ? hello[i + 1] : 0,
          n > 2 ? hello[i + 2] : 0);
    i += n;
  }
  service(); midi_poll_foreground(); service();
  assert(output_count && output[0][1] == 0xf0 &&
         output[output_count - 1][0] >= 5 && output[output_count - 1][0] <= 7);
  assert(visualizer_calls > 0);
#if SEEK_DIAGNOSTICS
  midi_test.command = 1;
  for (unsigned i = 0; i < 1000 && midi_test.status != 2; ++i) {
    test_now += 500; service(); midi_poll_foreground();
    assert(midi_test.status != 3);
  }
  assert(midi_test.status == 2);
  for (unsigned i = 0; i < 64 && tail != head; ++i) service();
  bool recovery = false, retry = false;
  for (unsigned i = 0; i < output_count; ++i) {
    if (output[i][1] == 0xbf && output[i][2] == 123) recovery = true;
    if (output[i][1] == 0xbf && output[i][2] == 119) { assert(recovery); retry = true; }
  }
  assert(retry);
  midi_test.command = 2; midi_test.status = 0;
  for (unsigned i = 0; i < 2000 && midi_test.status != 2; ++i) {
    test_now += 500; service();
    if (core_midi_test_reconnecting == 2) tud_mount_cb();
    midi_poll_foreground(); assert(midi_test.status != 3);
  }
  assert(midi_test.status == 2 && midi_test.polls > 0 && midi_test.dispatch_attempts > 0);
  unsigned expired_before = core_midi_stats.expired_clocks;
  core_midi_test_pause_realtime_us = 60000; service();
  assert(core_midi_test_realtime_paused);
  assert(core_midi_send((uint8_t[]){0xf8}, 1));
  assert(core_midi_send((uint8_t[]){0xfc}, 1));
  test_now += 60001; service();
  assert(!core_midi_test_realtime_paused && core_midi_stats.expired_clocks == expired_before + 1);
  assert(output[output_count - 1][1] == 0xfc);
  puts("PASS: diagnostics-only CC overload/retry and injected parser reconnect scenarios");
#endif
  puts("PASS: production foreground empty/filtered/bounded polling, time rollover, RX session isolation and fresh command response");
}
