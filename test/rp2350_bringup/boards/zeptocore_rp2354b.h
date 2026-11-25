#ifndef ZEPTOCORE_RP2354B_H
#define ZEPTOCORE_RP2354B_H

// Custom carrier documented in ~/Documents/weact-rp2350/AGENTS.md.
// This is RP2354B, not the commercial WeAct RP2350 core module.
pico_board_cmake_set(PICO_PLATFORM, rp2350)
#define PICO_RP2350A 0
#define PICO_DEFAULT_LED_PIN 25
#define PICO_BOOT_STAGE2_CHOOSE_W25Q080 1
#define PICO_FLASH_SPI_CLKDIV 4
pico_board_cmake_set_default(PICO_FLASH_SIZE_BYTES, (2 * 1024 * 1024))
#define PICO_FLASH_SIZE_BYTES (2 * 1024 * 1024)

#endif
