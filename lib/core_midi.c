// Copyright 2026 Zack Scholl. SPDX-License-Identifier: GPL-3.0-only
#include "core_midi.h"
#if CORE_MIDI_TRANSPORT
#include <stdatomic.h>
#include <string.h>
#ifdef CORE_MIDI_HOST_TEST
#include "core_midi_test_backend.h"
#else
#include "hardware/irq.h"
#include "hardware/sync.h"
#include "pico/stdlib.h"
#include "tusb.h"
static uint32_t lock(void) { return save_and_disable_interrupts(); }
static void unlock(uint32_t state) { restore_interrupts(state); }
static uint32_t now_us(void) { return time_us_32(); }
#endif

enum { NORMAL = 128, REALTIME = 64, RECEIVE = 128, FRAMES = 4, PAYLOAD = 300 };
enum { SHORT = 0, SYSEX = 1 };
typedef struct {
  uint32_t epoch, generation;
  uint8_t packet[4], kind, slot;
  _Atomic uint8_t ready;
} message;
typedef struct { uint32_t at; uint8_t status; } realtime;
typedef struct { uint16_t length, offset; bool used; uint8_t data[PAYLOAD+2]; } frame;
static message messages[NORMAL];
static realtime clocks[REALTIME];
static frame frames[FRAMES];
static core_midi_event received[RECEIVE];
static volatile uint32_t head, tail, clock_head, clock_tail, rx_head, rx_tail, epoch;
static volatile uint32_t generations[16];
static volatile uint16_t recover_channels;
static bool initialized, owner;
static volatile bool connected;
static uint32_t previous_service;
volatile core_midi_stats_t core_midi_stats;
#if SEEK_DIAGNOSTICS
volatile uint32_t core_midi_test_stall_us;
volatile uint32_t core_midi_test_pause_tx_us, core_midi_test_tx_paused;
volatile uint32_t core_midi_test_pause_realtime_us, core_midi_test_realtime_paused;
volatile uint32_t core_midi_test_reconnect_us, core_midi_test_reconnecting;
static uint32_t test_pause_at, test_pause_duration, test_disconnect_at, test_disconnect_duration;
static uint32_t test_realtime_at, test_realtime_duration;
static bool test_wait_mount;
#endif
_Static_assert(sizeof(messages)+sizeof(clocks)+sizeof(frames)+sizeof(received)+
               sizeof(generations)+sizeof(core_midi_stats_t)+256 < 6144,
               "MIDI storage exceeds 6 KiB");

static void maximum(volatile uint32_t *value, uint32_t candidate) {
  if (candidate > *value) *value = candidate;
}
bool core_midi_ready(void) { return connected; }
bool core_midi_active(void) { return initialized; }

core_midi_tx_state core_midi_channel_state(uint8_t channel) {
  uint32_t saved = lock();
  core_midi_tx_state state = {epoch, generations[channel & 15]};
  unlock(saved);
  return state;
}

// Only the software IRQ changes USB session state. Do not reuse unpublished
// reservations: a preempted foreground producer may still be copying a frame.
static void session(bool ready) {
  uint32_t saved = lock();
  connected = ready;
  ++epoch;
  clock_tail = clock_head;
  rx_tail = rx_head;
  recover_channels = 0;
  ++core_midi_stats.sessions;
  unlock(saved);
}
void tud_mount_cb(void) {
#if SEEK_DIAGNOSTICS
  test_wait_mount = false;
  core_midi_test_reconnecting = 0;
#endif
  session(true);
}
void tud_umount_cb(void) { session(false); }
void tud_suspend_cb(bool wakeup) { (void)wakeup; session(false); }
void tud_resume_cb(void) { session(true); }

static bool reject(uint8_t status) {
  ++core_midi_stats.rejected;
  if (status >= 0x80 && status < 0xf0) {
    unsigned channel = status & 15;
    if (!(recover_channels & (1u << channel))) ++generations[channel];
    recover_channels |= 1u << channel;
  }
  return false;
}

bool core_midi_send(const uint8_t *bytes, uint32_t count) {
#ifndef CORE_MIDI_HOST_TEST
  if (get_core_num() != 0) return false;
#endif
  if (!bytes || count == 0 || count > 3) return false;
  uint8_t status = bytes[0];
  unsigned expected = 0;
  if(status>=0x80 && status<0xf0) expected=(status>>4)==0xc || (status>>4)==0xd ? 2:3;
  else if(status>=0xf8 || status==0xf6) expected=1;
  else if(status==0xf1 || status==0xf3) expected=2;
  else if(status==0xf2) expected=3;
  if(count!=expected)return false;
  for(unsigned i=1;i<count;++i)if(bytes[i]>=0x80)return false;
  uint32_t saved = lock();
  if (!connected) { unlock(saved); return false; }
  if (count == 1 && status >= 0xf8) {
    // Reserve 16 entries for transport; a clock flood cannot evict Stop.
    uint32_t used = clock_head-clock_tail;
    if (used >= (status == 0xf8 ? REALTIME-16 : REALTIME)) {
      ++core_midi_stats.rejected;
      unlock(saved); return false;
    }
    clocks[clock_head++ % REALTIME] = (realtime){now_us(), status};
    maximum(&core_midi_stats.realtime_high_water, used+1);
    unlock(saved); return true;
  }
  uint8_t cin = status >> 4;
  if (status >= 0xf0) cin = count == 1 ? 5 : count == 2 ? 2 : 3;
  bool channel_message = status >= 0x80 && status < 0xf0;
  if (head-tail == NORMAL || (channel_message && (recover_channels & (1u << (status & 15))))) {
    bool result = reject(status); unlock(saved); return result;
  }
  message *m = &messages[head++ % NORMAL];
  m->epoch = epoch; m->kind = SHORT; m->generation = generations[status & 15];
  m->packet[0] = cin;
  memset(m->packet+1, 0, 3); memcpy(m->packet+1, bytes, count);
  atomic_store_explicit(&m->ready, 1, memory_order_release);
  maximum(&core_midi_stats.tx_high_water, head-tail);
  unlock(saved); return true;
}

bool core_midi_sysex(const uint8_t *payload, uint32_t count) {
#ifndef CORE_MIDI_HOST_TEST
  if (get_core_num() != 0) return false;
#endif
  if (count > PAYLOAD || (count && !payload)) {
    uint32_t saved=lock(); ++core_midi_stats.oversized; unlock(saved); return false;
  }
  // SysEx payloads must be 7-bit; never publish a malformed/partial frame.
  for (unsigned i=0; i<count; ++i) if (payload[i] >= 0x80) return false;
  uint32_t saved = lock();
  if (!connected) { unlock(saved); return false; }
  unsigned slot = 0;
  while (slot < FRAMES && frames[slot].used) ++slot;
  if (slot == FRAMES || head-tail == NORMAL) {
    ++core_midi_stats.rejected; unlock(saved); return false;
  }
  frame *f = &frames[slot]; f->used = true;
  message *m = &messages[head++ % NORMAL];
  m->epoch = epoch; m->kind = SYSEX; m->slot = slot;
  maximum(&core_midi_stats.tx_high_water, head-tail);
  unlock(saved);
  // The reservation remains unready if the worker preempts this copy.
  f->data[0] = 0xf0;
  if (count) memcpy(f->data+1, payload, count);
  f->data[count+1] = 0xf7; f->length = count+2; f->offset = 0;
  atomic_store_explicit(&m->ready, 1, memory_order_release);
  return true;
}

bool core_midi_receive(core_midi_event *event) {
  uint32_t saved = lock();
  if (rx_head == rx_tail) { unlock(saved); return false; }
  *event = received[rx_tail++ % RECEIVE];
  unlock(saved); return true;
}
void core_midi_record_dispatch(uint32_t at) {
  maximum(&core_midi_stats.max_dispatch_us, now_us()-at);
}
void core_midi_foreground_checkpoint(void) {
#if SEEK_DIAGNOSTICS
  uint32_t delay = core_midi_test_stall_us;
  if (delay) {
    core_midi_test_stall_us = 0;
    ++core_midi_stats.foreground_stalls;
    busy_wait_us_32(delay > 1000000 ? 1000000 : delay);
  }
#endif
}

#if SEEK_DIAGNOSTICS
bool core_midi_test_receive(const uint8_t packet[4]) {
  uint32_t saved = lock();
  if (!connected || rx_head - rx_tail == RECEIVE) { unlock(saved); return false; }
  core_midi_event *event = &received[rx_head++ % RECEIVE];
  memcpy(event->packet, packet, 4);
  event->received_us = now_us(); event->session = epoch;
  ++core_midi_stats.rx_packets;
  maximum(&core_midi_stats.rx_high_water, rx_head - rx_tail);
  unlock(saved);
  return true;
}
static void test_service(void) {
  uint32_t pause = core_midi_test_pause_tx_us;
  if (pause) {
    core_midi_test_pause_tx_us = 0;
    test_pause_at = now_us(); test_pause_duration = pause > 1000000 ? 1000000 : pause;
    core_midi_test_tx_paused = 1;
  }
  if (core_midi_test_tx_paused && now_us() - test_pause_at >= test_pause_duration)
    core_midi_test_tx_paused = 0;
  uint32_t realtime_pause = core_midi_test_pause_realtime_us;
  if (realtime_pause) {
    core_midi_test_pause_realtime_us = 0;
    test_realtime_at = now_us();
    test_realtime_duration = realtime_pause > 1000000 ? 1000000 : realtime_pause;
    core_midi_test_realtime_paused = 1;
  }
  if (core_midi_test_realtime_paused && now_us() - test_realtime_at >= test_realtime_duration)
    core_midi_test_realtime_paused = 0;
  uint32_t reconnect = core_midi_test_reconnect_us;
  if (reconnect && !core_midi_test_reconnecting) {
    core_midi_test_reconnect_us = 0;
    test_disconnect_at = now_us();
    test_disconnect_duration = reconnect < 250000 ? 250000 : reconnect > 1000000 ? 1000000 : reconnect;
    test_wait_mount = true; core_midi_test_reconnecting = 1;
    tud_disconnect(); session(false);
  }
  if (core_midi_test_reconnecting == 1 && now_us() - test_disconnect_at >= test_disconnect_duration) {
    core_midi_test_reconnecting = 2;
    tud_connect();
  }
}
#endif

static void consume(message *m) {
  if (m->kind == SYSEX) frames[m->slot].used = false;
  atomic_store_explicit(&m->ready, 0, memory_order_release);
  ++tail;
}

static void service(void) {
  if (owner || !initialized) return;
  owner = true;
  uint32_t started = now_us();
  if (previous_service) maximum(&core_midi_stats.max_service_gap_us, started-previous_service);
  previous_service = started;
  ++core_midi_stats.services;
  tud_task_ext(0, true);
#if SEEK_DIAGNOSTICS
  test_service();
#endif
  bool ready = tud_mounted() && !tud_suspended();
#if SEEK_DIAGNOSTICS
  if (test_wait_mount) ready = false;
#endif
  if (ready != connected) session(ready);
  // Discard old-session messages, including reservations published after reset.
  for (unsigned i=0; i<NORMAL && tail!=head; ++i) {
    message *m=&messages[tail % NORMAL];
    if (!atomic_load_explicit(&m->ready, memory_order_acquire)) break;
    if (connected && m->epoch == epoch) break;
    consume(m);
  }
  if (connected) {
    for (unsigned i=0; i<32 && rx_head-rx_tail<RECEIVE; ++i) {
      core_midi_event *event = &received[rx_head % RECEIVE];
      if (!tud_midi_n_packet_read(0, event->packet)) break;
      event->received_us = now_us();
      event->session = epoch;
      ++rx_head; ++core_midi_stats.rx_packets;
      maximum(&core_midi_stats.rx_high_water, rx_head-rx_tail);
    }
    for (unsigned i=0; i<16; ++i) {
      if (clock_tail != clock_head) {
#if SEEK_DIAGNOSTICS
        if (core_midi_test_realtime_paused) break;
#endif
        realtime c = clocks[clock_tail % REALTIME];
        if (c.status == 0xf8 && now_us()-c.at > 20000) {
          ++clock_tail; ++core_midi_stats.expired_clocks; continue;
        }
        uint8_t packet[4] = {0x0f,c.status,0,0};
        if (!tud_midi_n_packet_write(0,packet)) break;
        ++clock_tail; ++core_midi_stats.tx_packets;
        if(c.status==0xf8) maximum(&core_midi_stats.max_clock_residence_us,now_us()-c.at);
        continue;
      }
#if SEEK_DIAGNOSTICS
      if (core_midi_test_tx_paused) break;
#endif
      message *m = tail == head ? NULL : &messages[tail % NORMAL];
      if (m && !atomic_load_explicit(&m->ready,memory_order_acquire)) break;
      if (m && m->epoch != epoch) { consume(m); continue; }
      bool active_sysex = m && m->kind==SYSEX && frames[m->slot].offset;
      if (recover_channels && !active_sysex) {
        unsigned ch=0; while (!(recover_channels & (1u<<ch))) ++ch;
        uint8_t packet[4]={0x0b,0xb0|ch,123,0};
        if (!tud_midi_n_packet_write(0,packet)) break;
        uint32_t saved=lock();
        recover_channels &= ~(1u<<ch);
        unlock(saved);
        ++core_midi_stats.recoveries;
        ++core_midi_stats.tx_packets; continue;
      }
      if (!m) break;
      uint8_t packet[4];
      if(m->kind==SYSEX) {
        frame *f=&frames[m->slot]; unsigned remaining=f->length-f->offset;
        unsigned count=remaining<3?remaining:3;
        packet[0]=remaining<=3?4+remaining:4;
        memset(packet+1,0,3); memcpy(packet+1,f->data+f->offset,count);
        if(!tud_midi_n_packet_write(0,packet))break;
        f->offset+=count;
        if(f->offset==f->length)consume(m);
      } else {
        uint8_t status=m->packet[1];
        if(status>=0x80 && status<0xf0 && m->generation!=generations[status&15]) {
          consume(m); continue;
        }
        if(!tud_midi_n_packet_write(0,m->packet))break;
        consume(m);
      }
      ++core_midi_stats.tx_packets;
    }
  }
  maximum(&core_midi_stats.max_service_us, now_us()-started);
  owner = false;
}

#ifndef CORE_MIDI_HOST_TEST
static int software_irq;
static struct repeating_timer service_timer;
static bool tick(struct repeating_timer *timer) {
  (void)timer; irq_set_pending(software_irq); return true;
}
bool core_midi_init(void) {
  if (initialized) return true;
  software_irq = user_irq_claim_unused(false);
  if(software_irq < 0) { ++core_midi_stats.init_failures; return false; }
  irq_set_exclusive_handler(software_irq,service);
  irq_set_priority(software_irq,PICO_LOWEST_IRQ_PRIORITY);
  initialized = true;
  tusb_init();
  irq_set_enabled(software_irq,true);
  if(!add_repeating_timer_us(-500,tick,NULL,&service_timer)) {
    irq_set_enabled(software_irq,false); irq_remove_handler(software_irq,service);
    user_irq_unclaim(software_irq); initialized=false;
    // Do not leave an enumerated device and live USB IRQ with no task owner.
    tud_disconnect();
    tud_deinit(0);
    ++core_midi_stats.init_failures; return false;
  }
  return true;
}
#else
bool core_midi_init(void) { initialized=true; return true; }
#endif
#endif
