#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "hardware/spi.h"
#include "../../lib/font.h"

enum {
    LCD_CS = 33, LCD_CLK = 34, LCD_DIN = 35,
    LCD_BL = 36, LCD_DC = 37, LCD_RST = 38,
    WIDTH = 320, HEIGHT = 240
};

static uint8_t pixels[HEIGHT][WIDTH * 2];
volatile uint32_t screen_frames;
volatile uint32_t screen_heartbeat;

static void output_pin(uint pin, bool level) {
    gpio_init(pin);
    gpio_put(pin, level);
    gpio_set_dir(pin, GPIO_OUT);
}

static void command(uint8_t cmd, const uint8_t *data, size_t count) {
    gpio_put(LCD_CS, 0);
    gpio_put(LCD_DC, 0);
    spi_write_blocking(spi0, &cmd, 1);
    if (count) {
        gpio_put(LCD_DC, 1);
        spi_write_blocking(spi0, data, count);
    }
    gpio_put(LCD_CS, 1);
}

#define REG(cmd, ...) do { \
    const uint8_t data[] = {__VA_ARGS__}; \
    command(cmd, data, sizeof(data)); \
} while (0)

static void lcd_init(void) {
    output_pin(LCD_CS, 1);
    output_pin(LCD_DC, 1);
    output_pin(LCD_RST, 1);
    output_pin(LCD_BL, 0);
    spi_init(spi0, 8000000);
    spi_set_format(spi0, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    gpio_set_function(LCD_CLK, GPIO_FUNC_SPI);
    gpio_set_function(LCD_DIN, GPIO_FUNC_SPI);
    const uint buttons[] = {32, 39, 30, 31};
    for (uint i = 0; i < count_of(buttons); ++i) {
        gpio_init(buttons[i]);
        gpio_pull_up(buttons[i]);
    }
    sleep_ms(100);
    gpio_put(LCD_RST, 0);
    sleep_ms(100);
    gpio_put(LCD_RST, 1);
    sleep_ms(100);

    // ST7789 panel parameters from Waveshare's Pico-LCD-2 example:
    // https://github.com/waveshare/Pico_code/blob/main/c/lib/LCD/LCD_2in.c
    REG(0x3a, 0x05); // RGB565
    REG(0xb2, 0x0c, 0x0c, 0x00, 0x33, 0x33);
    REG(0xb7, 0x35);
    REG(0xbb, 0x1f);
    REG(0xc0, 0x2c);
    REG(0xc2, 0x01);
    REG(0xc3, 0x12);
    REG(0xc4, 0x20);
    REG(0xc6, 0x0f);
    REG(0xd0, 0xa4, 0xa1);
    REG(0xe0, 0xd0, 0x08, 0x11, 0x08, 0x0c, 0x15, 0x39,
        0x33, 0x50, 0x36, 0x13, 0x14, 0x29, 0x2d);
    REG(0xe1, 0xd0, 0x08, 0x10, 0x08, 0x06, 0x06, 0x39,
        0x44, 0x51, 0x0b, 0x16, 0x14, 0x2f, 0x31);
    REG(0x36, 0xb0); // Landscape, rotated 180 degrees for the carrier.
    command(0x21, NULL, 0); // Inversion on for this IPS panel.
    command(0x11, NULL, 0); // Exit sleep.
    sleep_ms(120);
    command(0x29, NULL, 0); // Display on.
    sleep_ms(20);
}

static void rect(int x, int y, int w, int h, uint16_t color) {
    for (int row = y; row < y + h && row < HEIGHT; ++row) {
        for (int col = x; col < x + w && col < WIDTH; ++col) {
            pixels[row][col * 2] = color >> 8;
            pixels[row][col * 2 + 1] = color & 0xff;
        }
    }
}

static void text(int x, int y, const char *s, int scale, uint16_t color) {
    for (; *s; ++s, x += 6 * scale) {
        const uint8_t *glyph = &font_8x5[5 + ((unsigned char)*s - 32) * 5];
        for (int col = 0; col < 5; ++col) {
            for (int row = 0; row < 8; ++row) {
                if (glyph[col] & (1u << row))
                    rect(x + col * scale, y + row * scale, scale, scale, color);
            }
        }
    }
}

static void display(void) {
    REG(0x2a, 0x00, 0x00, 0x01, 0x3f);
    REG(0x2b, 0x00, 0x00, 0x00, 0xef);
    command(0x2c, NULL, 0);
    gpio_put(LCD_DC, 1);
    gpio_put(LCD_CS, 0);
    spi_write_blocking(spi0, &pixels[0][0], sizeof(pixels));
    gpio_put(LCD_CS, 1);
    ++screen_frames;
}

int main(void) {
    stdio_init_all();
    output_pin(PICO_DEFAULT_LED_PIN, 0);
    lcd_init();
    rect(0, 0, WIDTH, HEIGHT, 0x0843);
    rect(8, 8, WIDTH - 16, 2, 0x07ff);
    rect(8, HEIGHT - 10, WIDTH - 16, 2, 0x07ff);
    text(52, 76, "Hello world!", 3, 0xffff);
    text(76, 122, "RP2354B zeptocore", 2, 0x07ff);
    rect(40, 176, 80, 24, 0xf800);
    rect(120, 176, 80, 24, 0x07e0);
    rect(200, 176, 80, 24, 0x001f);
    display();
    gpio_put(LCD_BL, 1);
    while (true) {
        ++screen_heartbeat;
        gpio_put(PICO_DEFAULT_LED_PIN, screen_heartbeat & 1u);
        printf("LCD hello: frames=%lu heartbeat=%lu\n",
               (unsigned long)screen_frames, (unsigned long)screen_heartbeat);
        sleep_ms(500);
    }
}
