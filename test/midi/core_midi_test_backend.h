#include <assert.h>
static uint32_t test_now;
static unsigned locked;
static bool mounted=true, suspended, writable=true;
static uint8_t output[4096][4], input[4096][4];
static unsigned output_count,input_head,input_tail,tasks;
static void (*on_unlock)(void);
static uint32_t lock(void) { return locked++; }
static void unlock(uint32_t state) {
  assert(locked==state+1); locked=state;
  if(!locked && on_unlock) { void (*fn)(void)=on_unlock;on_unlock=NULL;fn(); }
}
static uint32_t now_us(void) { return test_now; }
#if SEEK_DIAGNOSTICS
static void busy_wait_us_32(uint32_t delay) { test_now += delay; }
static void tud_disconnect(void) { mounted = false; }
static void tud_connect(void) { mounted = true; }
#endif
static void tud_task_ext(unsigned timeout,bool irq) { assert(!timeout&&irq);++tasks; }
static bool tud_mounted(void) { return mounted; }
static bool tud_suspended(void) { return suspended; }
static bool tud_midi_n_packet_write(unsigned itf,const uint8_t packet[4]) {
  assert(!itf); if(!writable)return false;
  assert(output_count<4096);memcpy(output[output_count++],packet,4);return true;
}
static bool tud_midi_n_packet_read(unsigned itf,uint8_t packet[4]) {
  assert(!itf);if(input_head==input_tail)return false;
  memcpy(packet,input[input_tail++],4);return true;
}
