# RP2354B hardware bring-up

Standalone firmware for the custom board documented in
`~/Documents/weact-rp2350`, using the local Pico SDK. The board definition
selects the B variant's 48 GPIOs and 2 MB flash.

Run from the repository root:

```sh
cmake -S test/rp2350_bringup -B build-rp2350-bringup -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build-rp2350-bringup -j 8
openocd -f interface/cmsis-dap.cfg -c 'set USE_CORE 0' \
  -f target/rp2350.cfg -c 'adapter speed 1000' \
  -c 'program build-rp2350-bringup/rp2350_screen_hello.elf verify reset exit'
```

`rp2350_bringup` blinks GP25, reads the GP23 user button with a pull-up,
and provides a counter for debugger checks.

`rp2350_screen_hello` sends one 320×240 RGB565 frame to the Waveshare
Pico-LCD-2. Expect white **Hello world!**, cyan **RP2354B zeptocore**,
red/green/blue bars, and cyan horizontal borders on a dark background.
The backlight stays on and GP25 blinks. The display has no readback line;
successful SPI transmission requires a visual check to establish operation.

| Function | Carrier GPIO |
| --- | --- |
| SPI0 clock / data | 34 / 35 |
| CS / D/C / reset / backlight | 33 / 37 / 38 / 36 |
| KEY0 / KEY1 / KEY2 / KEY3, inputs with pull-ups | 32 / 39 / 30 / 31 |

Initialization parameters follow the
[Waveshare example](https://github.com/waveshare/Pico_code/blob/main/c/lib/LCD/LCD_2in.c),
with carrier-specific pins, an 8 MHz SPI clock, explicit reset/sleep delays,
and landscape orientation. Text uses the repository's existing `lib/font.h`.

Observed on 24 November 2026:

- USB BOOTSEL reported A4 silicon, QFN-80, chip ID `49e438048725d6d6`.
- The Raspberry Pi Debug Probe detected both Cortex-M33 cores over SWD.
- Both firmware images programmed through SWD and passed flash verification.
- GDB hit `bringup_tick`, read magic `0x2354b001`, and single-stepped the
  heartbeat from 32 to 33.
- The screen test completed one frame transfer. Live SWD reads showed
  `screen_frames=1` and `screen_heartbeat` advancing from 13 to 16.
- The user confirmed the display works, with the initial image upside down.
  The test now uses MADCTL 0xb0 to rotate that image 180 degrees.

Local logs and the verified original 2 MB flash backup are in
`artifacts/weact-rp2350-bringup/` (ignored by Git). The screen test is left
running with the debugger disconnected.

With the installed February 2025 OpenOCD build, its default SMP setup can
leave core 1 halted after a debug session. A halted core pauses the shared
timer, so startup sleeps can stall. Use the core-0 configuration above for
this single-core firmware. If an earlier SMP session left core 1 halted,
connect with `set USE_CORE both`, select `rp2350.dap.core1`, run `poll`, then
`resume` and `shutdown`. Live reads can check the counter without halting:
find the current symbol addresses with `arm-none-eabi-nm` first.
