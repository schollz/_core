// Application-only diagnostic scenarios, requested through the SWD mailbox.
// Included after the sampler callbacks; absent from production firmware.
#if CORE_MIDI_TRANSPORT && SEEK_DIAGNOSTICS
volatile midi_test_t midi_test;
static MidiOut midi_test_sender;
static uint32_t midi_test_started, midi_test_stale, midi_test_sessions, midi_test_recoveries;
static unsigned midi_test_case;

// Status: 0 idle, 1 running, 2 complete (host must verify wire data), 3 failed.
// Cases: 1 discarded CC + retry on channel 16; 2 injected partial command
// across a real USB disconnect/reconnect, without polling the parser between.
static bool midi_test_step(void) {
  if (midi_test.command && midi_test.status != 1) {
    midi_test_case = midi_test.command; midi_test.command = 0;
    midi_test.status = 1; midi_test.stage = 1;
    midi_test_started = time_us_32();
    midi_test_stale = midi_test.stale_completions;
    midi_test_sessions = midi_test.session_resets;
    midi_test_recoveries = core_midi_stats.recoveries;
    if (midi_test_case == 1) core_midi_test_pause_tx_us = 100000;
    else if (midi_test_case == 2) {
      static const uint8_t prefix[] = "\xf0" "core_cmd=1,key,00";
      _Static_assert((sizeof prefix - 1) % 3 == 0, "complete continuation packets");
      for (unsigned i = 0; i < sizeof prefix - 1; i += 3) {
        uint8_t packet[] = {4, prefix[i], prefix[i + 1], prefix[i + 2]};
        if (!core_midi_test_receive(packet)) midi_test.status = 3;
      }
      return true;
    } else midi_test.status = 3;
  }
  if (midi_test.status != 1) return true;
  if (time_us_32() - midi_test_started > 10000000) {
    midi_test.status = 3; return true;
  }
  if (midi_test_case == 1) {
    if (midi_test.stage == 1 && core_midi_test_tx_paused) {
      midi_test_sender = (MidiOut){.channel = 15, .last = -1, .last_cc_ch = -1};
      MidiOut_cc(&midi_test_sender, 119, 64);
      for (unsigned i = 0; i < 128; ++i)
        if (!core_midi_send((uint8_t[]){0x9f, 60, 1}, 3)) break;
      midi_test.stage = 2;
    } else if (midi_test.stage == 2 && !core_midi_test_tx_paused &&
               core_midi_stats.recoveries != midi_test_recoveries) {
      MidiOut_cc(&midi_test_sender, 119, 64);
      core_midi_tx_state state = core_midi_channel_state(15);
      if (midi_test_sender.last_cc_ch == 119 &&
          midi_test_sender.cc_state.session == state.session &&
          midi_test_sender.cc_state.generation == state.generation)
        midi_test.status = 2;
    }
    return true;
  }
  if (midi_test.stage == 1) {
    if (!midi_command_active) { midi_test.status = 3; return true; }
    core_midi_test_reconnect_us = 250000;
    midi_test.stage = 2;
    return false;
  }
  if (midi_test.stage == 2) {
    if (core_midi_test_reconnect_us || core_midi_test_reconnecting || !core_midi_ready())
      return false;
    if (!core_midi_test_receive((uint8_t[]){5, 0xf7, 0, 0})) return false;
    midi_test.stage = 3;
    return true;
  }
  midi_test.status = midi_test.stale_completions == midi_test_stale &&
                     midi_test.session_resets != midi_test_sessions ? 2 : 3;
  return true;
}
#endif
