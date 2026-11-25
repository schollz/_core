// Copyright 2026 Zack Scholl, GPLv3.0
#ifndef ZEPTOCORE_ST7789_H
#define ZEPTOCORE_ST7789_H
#include <stdbool.h>
#include <stdint.h>
enum {
    ST7789_WIDTH = 320, ST7789_HEIGHT = 240,
    ST7789_ROW_BYTES = ST7789_WIDTH / 8,
    ST7789_BUFFER_BYTES = ST7789_ROW_BYTES * ST7789_HEIGHT
};
bool st7789_init(void);
bool st7789_busy(void);
bool st7789_poll(void);
// LSB-first monochrome input: 1 background, 0 foreground. Copied before return.
bool st7789_submit_rows(unsigned first, unsigned count, const uint8_t *rows);
#endif
