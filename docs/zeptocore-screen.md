# RP2354B Zeptocore with screen

`make zeptocore-screen` builds full Zeptocore firmware for the custom RP2354B
carrier documented in `~/Documents/weact-rp2350`. Output is
`zeptocore-screen.uf2`; the ELF and map are in
`build-zeptocore-rp2350-screen/`. This target uses the local Pico SDK 2.3.1
and keeps its build separate from the RP2040 variants.

The configuration is in `cmake/zeptocore_screen.cmake`,
`cmake/boards/zeptocore_rp2354b.h`, and
`lib/cmake/zeptocore_screen_compile_definitions.cmake`. It selects the B
variant's 48 GPIOs, 2 MB internal flash, and the rated 150 MHz system clock.
USB MIDI, the original pads, knobs, clock input, effects and presets use
the existing Zeptocore controls. The three knobs use GP40–42 (ADC0–2).
The original GP29 header signal moves to GP43. GP23 is the carrier's user
button and is not driven as a Pico power-supply control.

## Display

The Waveshare Pico-LCD-2 uses an ST7789VW and 320×240 RGB565 pixels.
Its image is rotated 180 degrees from the first successful hardware test
with MADCTL `0xb0`.

| Function | Carrier GPIO |
| --- | --- |
| SPI0 clock / data | 34 / 35 |
| Chip select / D/C / reset / backlight | 33 / 37 / 38 / 36 |
| KEY0 / KEY1 / KEY2 / KEY3, pull-up inputs | 32 / 39 / 30 / 31 |

The screen shows bank, sample, BPM, waveform, slice boundaries, active slice,
source playback cursor, direction and transport status. White foreground is
drawn on a dark background. A missing or rejected waveform shows
**WAVEFORM UNAVAILABLE** while audio remains usable. Startup shows
**READING SD CARD**; mount failure shows **INSERT SD CARD** while the existing
card-retry loop runs.

The audio core publishes an atomic snapshot; it does no display I/O.
The foreground retains the current bank's 16 waveforms in a fixed 6144-byte
cache and reduces the 384 source columns to 304 visible waveform columns
using overlapping maximums. Eight monochrome rows use the existing metadata
scratch space. The driver copies and expands those rows into a private
5120-byte RGB565 DMA buffer before returning. SPI0 runs at 8 MHz, with a
dedicated TX DMA channel, foreground completion polling and no screen IRQ
or PIO state machine. A frame is scheduled no sooner than every 200 ms;
actual refresh also depends on foreground control work.

Waveform loading uses existing exclusive filesystem ownership, selected
sample first, with a bounded optional startup/transition budget. Remaining
loads resume only during acknowledged stopped playback. Bank changes,
cancellation and rollback invalidate stale data. Firmware generates no
waveform files.

## Prepare the card

Build and launch the updated native JUCE manager from this branch:

```sh
make sample-manager-run
```

Open the SD card as a project folder. Opening automatically prepares missing,
stale or corrupt `.0.wav.wfm` companions from committed audio, including when
Autosave is off. Pending edits remain pending. Import audio and save as usual;
new audio, metadata and waveform companions share the recoverable save
transaction. Moves, deletes and Undo carry the companions with the sample.
Metadata-only edits retain WAV bytes and reuse analysed peaks. Unchanged
waveforms retain their modification times.

Wait for opening/preparation and any save to finish, quit the manager, and
safely eject the card. Put it in the instrument and restart. If preparing a
project on another drive, copy the project contents, including companions,
to the card. Retain hidden `.core-manager` data to keep it editable.

Windowless preparation is also available:

```sh
"sample-manager/build/linux-x86_64/CoreSampleManager_artefacts/Release/_core sample manager" \
  --prepare-screen-waveforms /absolute/path/to/card
```

Close other manager windows using that project first. The command reports
the prepared/expected count. Older firmware ignores the companions.

## Companion format, version 1

For `bank1/0.0.wav`, the companion is `bank1/0.0.wav.wfm`. The format is
unchanged from `zack/adafruit-sharp`, so cards prepared there remain compatible.
Exactly 448 bytes are required; integers are little-endian.

| Offset | Type | Value |
| --- | --- | --- |
| 0 | 4 bytes | ASCII ZCW1 |
| 4 | u16 | Version 1 |
| 6 | u16 | 384 columns |
| 8 | u32 | Unpadded PCM byte count from `.info` |
| 12 | u32 | 44100 or 88200 Hz |
| 16 | u8 | 1 or 2 channels |
| 17 | u8 | Encoding 1: unsigned mirrored peak amplitude |
| 18 | u16 | Zero |
| 20 | u32 | FNV-1a of all `.info` bytes, seed 2166136261 |
| 24 | 32 bytes | SHA-256 of the complete primary WAV |
| 56 | u32 | IEEE CRC32 of bytes 64–447 |
| 60 | u32 | IEEE CRC32 of bytes 0–59 |
| 64 | 384 bytes | Peak magnitudes, 0 silence to 255 full-scale |

The manager checks complete audio fingerprints. Firmware validates length,
format, PCM size, rate, channel count, `.info` identity and both CRCs. It
does not read entire WAVs to verify their SHA-256. Reopen manually changed
audio in the manager before using the card.

## Validation, 24 November 2026

- `make zeptocore-screen` builds and fits the 2 MB flash configuration.
- The ordinary RP2040 Zeptocore firmware also builds with screen support off.
- `python3 test/screen/run.py` checks the shared golden format, every corrupt
  byte and truncation boundary, sparse slots, I/O failures, deadlines,
  cancellation, generation changes, raster bounds and narrow-peak reduction.
- `python3 test/bank_metadata/run.py` passes.
- All 13 native JUCE CTest suites pass, including screen companion generation,
  repair, metadata edits, movement, deletion and Undo.
- The initial Hello World display was visually confirmed by the user.
- The full firmware was flashed through the Raspberry Pi Debug Probe and
  passed verification. It mounted the existing card, loaded its metadata,
  opened audio and advanced playback while rendering frames.
- USB MIDI CC21 selection exercised five existing samples and returned to
  sample 1. Snapshots showed advancing source phase, with zero display
  transfer failures, waveform I/O errors, cache-allocation failures or
  media-ownership timeouts during that check. Minimum free heap at startup
  was 289232 bytes. Observed display refresh was approximately 3–4 fps.

The existing card's six waveform companions were absent. End-to-end visual
confirmation of waveforms on a manager-prepared card and listening checks
remain the user's next hardware test. Local logs, ELFs and raster output
are under `artifacts/weact-rp2350-bringup/` and the build directory.
