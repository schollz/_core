// Copyright 2026 Zack Scholl, GPLv3.0
#include "st7789.h"
#include "hardware/dma.h"
#include "pico/stdlib.h"
#include "hardware/spi.h"

enum {
    LCD_CS = 33, LCD_CLK = 34, LCD_DIN = 35,
    LCD_BL = 36, LCD_DC = 37, LCD_RST = 38,
    WIDTH = 320, HEIGHT = 240
};

static int tx_dma = -1;
static bool sending;
static uint32_t started;
static uint8_t packet[8 * ST7789_WIDTH * 2];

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

bool st7789_init(void) {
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
    if (tx_dma < 0) tx_dma = dma_claim_unused_channel(false);
    return tx_dma >= 0;
}

bool st7789_busy(void) { return sending; }

bool st7789_poll(void) {
    if (!sending) return true;
    if (dma_channel_is_busy(tx_dma) || spi_is_busy(spi0)) {
        if ((uint32_t)(time_us_32() - started) < 250000u) return true;
        dma_channel_abort(tx_dma);
        gpio_put(LCD_CS, 1);
        sending = false;
        return false;
    }
    while (spi_is_readable(spi0)) (void)spi_get_hw(spi0)->dr;
    spi_get_hw(spi0)->icr = SPI_SSPICR_RORIC_BITS;
    gpio_put(LCD_CS, 1);
    gpio_put(LCD_BL, 1);
    sending = false;
    return true;
}

bool st7789_submit_rows(unsigned first, unsigned count, const uint8_t *rows) {
    if (tx_dma < 0 || sending || !count || count > 8 ||
        first >= ST7789_HEIGHT || count > ST7789_HEIGHT - first) return false;
    unsigned length = count * ST7789_WIDTH;
    for (unsigned pixel = 0; pixel < length; ++pixel) {
        uint16_t color = (rows[pixel / 8] & (1u << (pixel % 8))) ? 0x0843 : 0xffff;
        packet[pixel * 2] = color >> 8;
        packet[pixel * 2 + 1] = color;
    }
    const uint8_t columns[] = {0, 0, 1, 0x3f};
    const uint8_t lines[] = {first >> 8, first, (first + count - 1) >> 8, first + count - 1};
    command(0x2a, columns, sizeof columns);
    command(0x2b, lines, sizeof lines);
    command(0x2c, NULL, 0);
    gpio_put(LCD_DC, 1);
    gpio_put(LCD_CS, 0);
    dma_channel_config config = dma_channel_get_default_config(tx_dma);
    channel_config_set_transfer_data_size(&config, DMA_SIZE_8);
    channel_config_set_read_increment(&config, true);
    channel_config_set_write_increment(&config, false);
    channel_config_set_dreq(&config, spi_get_dreq(spi0, true));
    started = time_us_32();
    sending = true;
    dma_channel_configure(tx_dma, &config, &spi_get_hw(spi0)->dr, packet, length * 2, true);
    return true;
}

