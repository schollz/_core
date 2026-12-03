#ifndef LIB_MIDI_COMM_H
#define LIB_MIDI_COMM_H 1
#include <stdarg.h> // Include this header for va_start, va_end, etc.
#include <stdio.h>  // Include for vsnprintf
#include "visualizer_telemetry.h"
#include "midi_receive.h"
#include "midi_backend.h"
#include "midi_dispatch.h"
#if CORE_MIDI_TRANSPORT
static bool midi_usb_timing_active;
static uint32_t midi_usb_timing_us;
#endif

uint32_t send_buffer_as_sysex(char *buffer, uint32_t bufsize)
{
  return midi_backend_sysex((const uint8_t *)buffer, bufsize);
}

uint32_t send_text_as_sysex(const char *text)
{
  return midi_backend_sysex((const uint8_t *)text, strlen(text));
}

void send_midi_clock(void) { midi_backend_realtime(0xf8); }
void send_midi_start(void) { midi_backend_realtime(0xfa); }
void send_midi_stop(void) { midi_backend_realtime(0xfc); }

void send_midi_note_on(uint8_t note, uint8_t velocity)
{
  if (midi_backend_ready())
    midi_backend_write((uint8_t[]){0x90, note, velocity}, 3);
}

int printf_sysex(const char *format, ...)
{
#if CORE_MIDI_TRANSPORT
  if (!midi_backend_ready()) return 0;
  char text[301]; va_list args;
  va_start(args,format); int n=vsnprintf(text,sizeof text,format,args); va_end(args);
  if(n<0)return 0;
  return midi_backend_sysex((const uint8_t *)text, (uint32_t)n);
#else
  if (!midi_backend_ready())
  {
    return 0;
  }
  va_list args;
  va_start(args, format);
  int text_length = vsnprintf(NULL, 0, format, args);
  va_end(args);

  char text[text_length + 1]; // +1 for null terminator
  va_start(args, format);
  vsnprintf(text, text_length + 1, format, args);
  va_end(args);

  return send_text_as_sysex(text);
#endif
}

typedef void (*midi_comm_callback)(uint8_t, uint8_t, uint8_t, uint8_t);

#ifdef INCLUDE_ZEPTOCORE
static char midi_command_buffer[64];
static uint8_t midi_command_length;
static bool midi_command_active;
#if CORE_MIDI_TRANSPORT
static uint32_t midi_command_session;
#endif

static void midi_command_reset(void)
{
  midi_command_active = false;
  midi_command_length = 0;
}

static void midi_command_execute(midi_comm_callback callback)
{
  midi_command_buffer[midi_command_length] = 0;
  const char *prefix = "core_cmd=1,";
  if (strncmp(midi_command_buffer, prefix, strlen(prefix)) != 0)
    return;
  const char *operation = midi_command_buffer + strlen(prefix);
#if CORE_MIDI_TRANSPORT && SEEK_DIAGNOSTICS
  ++midi_test.executions;
  if (strcmp(midi_command_buffer, "core_cmd=1,key,00") == 0)
    ++midi_test.stale_completions;
#endif
  if (strcmp(operation, "hello") == 0)
  {
    send_text_as_sysex("core_caps=1");
  }
  else if (strcmp(operation, "version") == 0)
  {
    send_text_as_sysex("version=v8.1.0");
  }
  else if (strcmp(operation, "bootloader") == 0)
  {
    send_text_as_sysex("command=reset");
    sleep_ms(10);
    reset_usb_boot(0, 0);
  }
  else if (callback != NULL)
  {
    // Only validated SysEx can enter the existing management handlers.
    if (strcmp(operation, "info") == 0)
      callback(0x80, 9, 4, 0);
    else if (strcmp(operation, "slices") == 0)
      callback(0x80, 9, 3, 0);
    else if (strcmp(operation, "view") == 0)
      callback(0x80, 9, 5, 0);
    else if (strncmp(operation, "key,", 4) == 0)
    {
      const char *digits = operation + 4;
      unsigned value = 0, length = 0;
      for (; digits[length]; ++length)
      {
        if (length >= 3 || digits[length] < '0' || digits[length] > '9')
          return;
        value = value * 10 + (unsigned)(digits[length] - '0');
      }
      if (length && value <= 127)
        callback(0x80, 9, (uint8_t)value, 1);
    }
  }
}

static void midi_command_packet(uint8_t cin, const uint8_t *bytes,
                                uint8_t length, midi_comm_callback callback)
{
  // Validate the entire USB event before consuming any of it. CIN 4 continues;
  // CIN 5/6/7 must end in F7. Realtime packets never enter this function.
  bool ending = cin != 4;
  for (uint8_t i = 0; i < length; ++i)
  {
    uint8_t b = bytes[i];
    if ((ending && i == length - 1) ? b != 0xf7
                                    : (b == 0xf0 ? i != 0 : b < 0x20 || b > 0x7e))
    {
      midi_command_reset();
      return;
    }
  }
  for (uint8_t i = 0; i < length; ++i)
  {
    uint8_t b = bytes[i];
    if (b == 0xf0)
    {
      midi_command_reset();
      midi_command_active = true;
    }
    else if (b == 0xf7)
    {
      if (midi_command_active)
        midi_command_execute(callback);
      midi_command_reset();
    }
    else if (midi_command_active)
    {
      if (midi_command_length == sizeof midi_command_buffer - 1)
      {
        midi_command_reset();
        return;
      }
      midi_command_buffer[midi_command_length++] = (char)b;
    }
  }
}
#endif

// True means one event was consumed, including filtered or malformed input.
bool midi_comm_task(midi_comm_callback callback, callback_int_int midi_note_on,
                    callback_int midi_note_off, callback_void midi_start,
                    callback_void midi_continue, callback_void midi_stop,
                    callback_void midi_timing,
                    callback_uint8_uint8_uint8 midi_control_change)
{
#ifdef INCLUDE_ZEPTOCORE
#if CORE_MIDI_TRANSPORT
  if (!core_midi_ready())
#else
  if (!tud_mounted())
#endif
  {
    midi_command_reset();
    return false;
  }
#endif
  // A stream read can merge a clock byte with part of the following note.
  // Consume one complete USB MIDI event per foreground iteration instead.
  uint8_t packet[4];
#if CORE_MIDI_TRANSPORT
  core_midi_event event;
  if (!core_midi_receive(&event)) return false;
#ifdef INCLUDE_ZEPTOCORE
  if (midi_command_session != event.session) {
    midi_command_reset();
    midi_command_session = event.session;
#if SEEK_DIAGNOSTICS
    ++midi_test.session_resets;
#endif
  }
#endif
  core_midi_record_dispatch(event.received_us);
  memcpy(packet,event.packet,4);
  midi_usb_timing_us=event.received_us;
  if ((packet[0] >> 4) != 0)
#else
  if (!tud_midi_n_packet_read(0, packet)) return false;
  if ((packet[0] >> 4) != 0)
#endif
  {
    return true;
  }
  static const uint8_t packet_lengths[16] = {
      0, 0, 2, 3, 3, 1, 2, 3, 3, 3, 3, 3, 2, 2, 3, 1};
  uint8_t cin = packet[0] & 0x0f;
  uint8_t bytes_read = packet_lengths[cin];
  uint8_t *midi_buffer = packet + 1;
  if (cin >= 4 && cin <= 7)
  {
#ifdef INCLUDE_ZEPTOCORE
    midi_command_packet(cin, midi_buffer, bytes_read, callback);
#endif
    return true;
  }
#ifdef INCLUDE_ZEPTOCORE
  // Channel/system-common traffic cancels a partial frame; realtime does not.
  if (cin != 15)
    midi_command_reset();
#endif
  if (!bytes_read)
  {
    return true;
  }
  // Channel-voice CINs must agree with the status and contain MIDI data bytes.
  if (cin >= 8 && cin <= 14 &&
      ((midi_buffer[0] >> 4) != cin || midi_buffer[1] >= 0x80 ||
       (bytes_read == 3 && midi_buffer[2] >= 0x80)))
  {
    return true;
  }
  if (cin == 15 && midi_buffer[0] == 0xf8)
  {
    // timing received
    usb_midi_present = true;
    if (midi_timing != NULL)
    {
#if CORE_MIDI_TRANSPORT
      midi_usb_timing_active=true;
#endif
      midi_timing();
#if CORE_MIDI_TRANSPORT
      midi_usb_timing_active=false;
#endif
    }
    return true;
  }
  else if (cin == 15 && midi_buffer[0] == 0xfa)
  {
    // start received
    usb_midi_present = true;
    if (midi_start != NULL)
    {
      midi_start();
    }
    return true;
  }
  else if (cin == 15 && midi_buffer[0] == 0xfb)
  {
    // continue received
    usb_midi_present = true;
    if (midi_continue != NULL)
    {
      midi_continue();
    }
    return true;
  }
  else if (cin == 15 && midi_buffer[0] == 0xfc)
  {
    // stop received
    usb_midi_present = true;
    if (midi_stop != NULL)
    {
      midi_stop();
    }
    return true;
  }
#ifdef INCLUDE_ZEPTOCORE
  if (cin < 8 || cin > 14 || !midi_receive_matches(midi_buffer[0]))
    return true;
#endif
  if (cin == 11 && midi_receive_matches(midi_buffer[0]))
  {
    uint8_t channel = midi_buffer[0] & 0xf;
#ifndef INCLUDE_ZEPTOCORE
    if (channel == 0 && midi_buffer[1] == 0)
    {
      send_text_as_sysex("command=reset");
      sleep_ms(10);
      reset_usb_boot(0, 0);
      return true;
    }
    else if (channel == 0 && midi_buffer[1] == 1)
    {
      send_text_as_sysex("version=v8.1.0");
      return true;
    }
#endif
    // CONTROL CHANGE
    if (midi_control_change != NULL)
    {
      midi_control_change(channel, midi_buffer[1], midi_buffer[2]);
    }
    return true;
  }
  else if (cin == 8 && midi_receive_matches(midi_buffer[0]))
  {
    // note off received
    usb_midi_present = true;
    if (midi_note_off != NULL)
    {
      midi_note_off(midi_buffer[1]);
    }
    return true;
  }
  else if (cin == 9 && midi_receive_matches(midi_buffer[0]))
  {
    // note on received
    usb_midi_present = true;
    if (midi_buffer[2] == 0)
    {
      if (midi_note_off != NULL)
        midi_note_off(midi_buffer[1]);
    }
    else if (midi_note_on != NULL)
    {
      midi_note_on(midi_buffer[1], midi_buffer[2]);
    }
    return true;
  }
#ifndef INCLUDE_ZEPTOCORE
  if (bytes_read == 3)
  {
    usb_midi_present = true;
    // Extract the status byte and MIDI channel
    uint8_t status = midi_buffer[0] & 0xF0;
    uint8_t channel = midi_buffer[0] & 0x0F;

    // Extract the note number and velocity
    uint8_t note = midi_buffer[1];
    uint8_t velocity = midi_buffer[2];
    if (callback != NULL)
    {
      callback(status, channel, note, velocity);
    }
  }
#endif
  return true;
}

#define printf printf_sysex
#endif
