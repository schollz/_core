#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#define PICO_LOWEST_IRQ_PRIORITY 255
static bool initialized,irq_available,timer_available,irq_enabled,usb_connected,usb_initialized;
static unsigned claims,deinits;
static int software_irq;
static struct repeating_timer {int unused;} service_timer;
static struct {unsigned init_failures;} core_midi_stats;
static void service(void) {}
static bool tick(struct repeating_timer *timer) {(void)timer;return true;}
static int user_irq_claim_unused(bool required) {assert(!required);++claims;return irq_available?5:-1;}
static void user_irq_unclaim(int irq) {assert(irq==5);}
static void irq_set_exclusive_handler(int irq,void (*handler)(void)) {assert(irq==5&&handler==service);}
static void irq_remove_handler(int irq,void (*handler)(void)) {assert(irq==5&&handler==service);}
static void irq_set_priority(int irq,unsigned priority) {assert(irq==5&&priority==255);}
static void irq_set_enabled(int irq,bool enabled) {assert(irq==5);irq_enabled=enabled;}
static void tusb_init(void) {usb_connected=usb_initialized=true;}
static void tud_disconnect(void) {usb_connected=false;}
static void tud_deinit(unsigned port) {assert(!port);usb_initialized=false;++deinits;}
static bool add_repeating_timer_us(int delay,bool (*callback)(struct repeating_timer *),void *data,struct repeating_timer *timer) {
  assert(delay==-500&&callback==tick&&!data&&timer==&service_timer);return timer_available;
}
#include "transport_init_under_test.h"
int main(void) {
  assert(!core_midi_init() && core_midi_stats.init_failures==1 && !usb_initialized);
  irq_available=true;
  assert(!core_midi_init() && core_midi_stats.init_failures==2);
  assert(!initialized&&!irq_enabled&&!usb_connected&&!usb_initialized&&deinits==1);
  timer_available=true;
  assert(core_midi_init() && initialized && irq_enabled && usb_connected);
  unsigned before=claims;assert(core_midi_init() && claims==before);
  puts("PASS: IRQ/timer exhaustion cleans up USB, retry and idempotent initialization");
}
