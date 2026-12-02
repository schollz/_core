#include <inttypes.h>
#include <stdio.h>
#include "pico/stdlib.h"

// Stable symbols for checking execution over SWD without relying on USB.
volatile uint32_t bringup_magic = 0x2354b001;
volatile uint32_t bringup_heartbeat;
volatile uint32_t bringup_button;

__attribute__((noinline)) void bringup_tick(void) {
    ++bringup_heartbeat;
    bringup_button = !gpio_get(23);
    gpio_put(PICO_DEFAULT_LED_PIN, bringup_heartbeat & 1u);
}

int main(void) {
    stdio_init_all();
    gpio_init(PICO_DEFAULT_LED_PIN);
    gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);
    gpio_init(23);
    gpio_pull_up(23);
    while (true) {
        bringup_tick();
        printf("RP2354B bringup magic=%08" PRIx32 " heartbeat=%" PRIu32
               " button=%" PRIu32 "\n", bringup_magic, bringup_heartbeat,
               bringup_button);
        sleep_ms(500);
    }
}
