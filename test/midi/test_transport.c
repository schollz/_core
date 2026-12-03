// Exercise production queue and service code with adversarial scheduling.
#define CORE_MIDI_TRANSPORT 1
#define CORE_MIDI_HOST_TEST 1
#define INCLUDE_ZEPTOCORE 1
#define INCLUDE_MIDI 1
#define ZEPTOCORE_VISUALIZER 1
#define ZV_HOST_TEST 1
#include "../../lib/core_midi.c"
#include "../../lib/visualizer_telemetry.c"
#include <stdio.h>

static void step(void) { test_now+=500;service(); }
static void clear(void) {
  mounted=true;suspended=false;writable=true;on_unlock=NULL;
  session(true);for(unsigned i=0;i<16;++i)step();
  output_count=input_head=input_tail=0;
  memset((void *)&core_midi_stats,0,sizeof core_midi_stats);
}
static void preempt_copy(void) {
  service(); // Reserved frame must not be visible before its payload is copied.
  assert(output_count==0);
  session(false);session(true);
  assert(core_midi_send((uint8_t[]){0xfa},1));
}
int main(void) {
  core_midi_init();clear();
  assert(!core_midi_send((uint8_t[]){0x90},1));
  assert(!core_midi_send((uint8_t[]){0x90,128,100},3));
  assert(!core_midi_send((uint8_t[]){0x70,60,100},3));
  assert(!core_midi_send((uint8_t[]){0xf0},1));
  assert(core_midi_send((uint8_t[]){0x90,60,100},3));
  assert(core_midi_sysex((const uint8_t *)"hello",5));
  assert(core_midi_send((uint8_t[]){0x80,60,0},3));
  assert(core_midi_send((uint8_t[]){0xfa},1));
  writable=false;step();assert(output_count==0 && tail!=head);
  writable=true;step();
  assert(output_count==6 && output[0][1]==0xfa && output[1][1]==0x90);
  assert(output[2][0]==4 && output[2][1]==0xf0);
  assert(output[4][0]==5 && output[4][1]==0xf7 && output[5][1]==0x80);
  clear();
  uint8_t payload[300];memset(payload,'a',sizeof payload);
  assert(core_midi_sysex(payload,300));step();assert(output_count==16);
  assert(core_midi_send((uint8_t[]){0xf8},1));step();
  assert(output[16][1]==0xf8);while(tail!=head)step();
  assert(output[output_count-1][0]==6 && output[output_count-1][2]==0xf7);
  assert(!core_midi_sysex(payload,301));
  clear();
  on_unlock=preempt_copy;
  assert(core_midi_sysex(payload,300));step();
  assert(output_count==1 && output[0][1]==0xfa && tail==head);
  for(unsigned i=0;i<FRAMES;++i)assert(!frames[i].used);
  clear();
  for(unsigned i=0;i<NORMAL;++i)assert(core_midi_send((uint8_t[]){0x90,60,100},3));
  assert(!core_midi_send((uint8_t[]){0x80,60,0},3));
  assert(!core_midi_send((uint8_t[]){0x90,61,100},3));
  while(tail!=head || recover_channels)step();
  assert(output_count==1 && output[0][1]==0xb0 && output[0][2]==123);
  assert(core_midi_stats.recoveries==1);
  assert(core_midi_send((uint8_t[]){0x90,62,100},3));step();assert(output_count==2);
  clear();
  for(unsigned i=0;i<REALTIME-16;++i)assert(core_midi_send((uint8_t[]){0xf8},1));
  assert(!core_midi_send((uint8_t[]){0xf8},1));
  assert(core_midi_send((uint8_t[]){0xfc},1));
  test_now+=21000;for(unsigned i=0;i<4;++i)step();
  assert(output_count==1 && output[0][1]==0xfc);
  assert(core_midi_stats.expired_clocks==REALTIME-16);
  clear();
  test_now=0xffffff00;assert(core_midi_send((uint8_t[]){0xf8},1));
  step();assert(output_count==1 && core_midi_stats.max_clock_residence_us==500);
  clear();
  for(unsigned i=0;i<200;++i)memcpy(input[input_head++],(uint8_t[]){0xf,0xf8,0,0},4);
  for(unsigned i=0;i<5;++i)step();
  assert(rx_head-rx_tail==RECEIVE && input_tail==RECEIVE);
  core_midi_event e;test_now+=1000;assert(core_midi_receive(&e));
  core_midi_record_dispatch(e.received_us);assert(core_midi_stats.max_dispatch_us>=1000);
  step();assert(input_tail==RECEIVE+1);
  suspended=true;step();assert(!core_midi_ready() && !core_midi_receive(&e));
  assert(!core_midi_send((uint8_t[]){0xf8},1));
  suspended=false;input_head=input_tail;step();assert(core_midi_ready());
  clear();
  zv_snapshot snapshot={.bank=1,.sample=2,.slice=3,.trigger=4,.bpm=120,.valid=true};
  zv_publish(&snapshot);
  assert(zv_command(0x80,9,5,0,test_now));
  // Saturate the frame pool: telemetry must retain a complete frame for retry.
  for(unsigned i=0;i<FRAMES;++i)assert(core_midi_sysex((const uint8_t *)"x",1));
  zv_service(test_now,true,NULL);assert(zv_tx_pending());
  step();zv_service(test_now,true,NULL);assert(!zv_tx_pending());
  message *view=&messages[tail%NORMAL];
  assert(view->kind==SYSEX && memcmp(frames[view->slot].data+1,"view=2,",7)==0);
  assert(core_midi_send((uint8_t[]){0xf8},1));
  unsigned before=output_count;step();assert(output[before][1]==0xf8 && output[before+1][1]==0xf0);
  puts("PASS: transport ordering, backpressure, frame preemption/reset, overload recovery, clock expiry, rollover, bounded RX and reconnect");
}
