# Zeptocore USB MIDI transport

Native Zeptocore MIDI builds use `lib/core_midi.c` on both RP2040 and the
RP2354B screen carrier. Other products and the desktop engine retain their
existing service paths. USB identity, channel mappings, management protocol,
clock estimator and transport actions are unchanged. In particular, Continue
still performs the existing Start action.

## Execution contexts

The USB hardware interrupt remains TinyUSB's controller handler. A separate,
lowest-priority software interrupt on core 0 owns all application TinyUSB
calls. A 500 microsecond timer only pends that software interrupt; musical
timers, audio interrupts and the hardware USB interrupt can preempt it.

One service invocation handles at most 16 TinyUSB events, 32 received MIDI
packets and 16 outgoing packets. It does not parse commands, modify sampler
state, format text, access storage, allocate memory or wait for the host.
The Pico OS mutexes remain uncontended because no other application context
enters TinyUSB. The existing endpoint timeout workaround is retained.

Foreground and timer producers submit messages through IRQ-safe reservations.
Bulk SysEx copies happen with interrupts enabled. The consumer does not see
a reservation until publication; it never waits for a paused producer.
Core 1 may publish existing audio/visualizer snapshots but cannot submit USB
messages. Its incidental diagnostic prints are rejected without blocking.

Foreground dispatch consumes at most 32 events or 500 microseconds between
callbacks and stops on the first empty receive. Consumed malformed or filtered
events still count toward that budget. Existing callbacks can take longer individually; this is not a
hard realtime guarantee for sampler commands or filesystem operations.
Dispatch occurs around media work, between button scans and between screen
drawing steps. The screen draws at most eight rows per step using a frozen
snapshot and only submits a complete frame to DMA. DMA storage remains
immutable until the transfer ends.

`midi_dispatch.h` declares the application checkpoint, `midi_poll_foreground`.
The transport API has no sampler callbacks or application polling entrypoint.
`midi_backend.h` centralizes queued, legacy direct-write and visualizer
realtime backend selection. Their different queue policies remain separate.

## Delivery and backpressure

Fixed queues contain 64 realtime events, 128 ordinary message descriptors,
four SysEx frames (300 payload bytes each), and 128 received packets with
microsecond timestamps. A compile-time assertion limits transport storage,
including its counters and bookkeeping allowance, to 6 KiB. No queue allocates
memory at runtime.

- The realtime FIFO preserves clock/transport ordering and reserves 16 entries
  for non-clock realtime traffic. It takes priority over ordinary traffic.
- Ordinary messages retain FIFO order. A complete SysEx frame is accepted
  atomically; only realtime messages can interrupt its transmission. Oversized
  or non-7-bit payloads are rejected, never truncated onto the wire.
- A failed USB write retains the message for retry. Legacy send helpers now
  report bytes accepted into this queue, not confirmation of host receipt.
  Note and CC bookkeeping advances only after acceptance.
  CC suppression also checks the session, channel and 32-bit recovery generation.
  Recovery or reconnect invalidates remembered values, allowing an identical
  next send. Values are not automatically replayed. The cache records a stamp
  captured before enqueue so a preempting recovery cannot validate lost data.
- Musical TX overflow rejects a whole message and requests CC123 (All Notes
  Off) recovery on the affected channel. A generation change invalidates
  that channel's older queued musical messages. New Note Ons are rejected
  until recovery is submitted; management frames retain their framing.
- Clocks older than 20 ms expire instead of being replayed in a burst.
  Rejections, expirations, recovery and occupancy are visible in counters.
- RX stops draining TinyUSB when its queue is full, allowing USB backpressure.
  The firmware never grows the queue or silently overwrites accepted events.
- Mount, unmount, suspend and resume start a new transport epoch. Old queues
  are discarded without reusing an unpublished producer's reservation.
  Each RX event carries its session identity. Before parsing an event from a
  changed session, foreground resets its partial command, even if it never
  polled while disconnected. The USB worker never mutates parser state.
  Musical packets received before foreground startup is ready are discarded.

Receive timestamps are captured when the software service reads a packet.
They are **not wire-arrival timestamps**: USB/host batching and backpressure
can still delay them. The existing clock estimator and soft-sync bookkeeping
use those timestamps rather than the later foreground dispatch time. CV and
one-wire callers keep their existing current-time adapter.

## USB address timing

The original firmware could defer a SET_ADDRESS status completion for over
4 ms while scanning buttons. The USB address must instead be usable within
the USB 2.0 section 9.2.6.3 recovery interval of 2 ms.

Build-local, guarded TinyUSB overlays apply the address in the EP0 IN
status-completion interrupt, before queuing its deferred notification. The
old foreground hook cannot replay an obsolete address. Pending state is
cleared on initialization, reset, cancellation, replacement SETUP, stall,
disconnect and deinitialization. Address zero is supported.

The pinned Pico SDK uses this same USB port for RP2040 and RP2350. No
CPU-specific register assumptions are added. The overlay generator preserves
upstream licenses and refuses an unexpected upstream layout. It leaves the
SDK sources untouched; only the pre-existing endpoint-mutex patch still
updates its original SDK file.

## Builds and diagnostics

Normal `make zeptocore` and `make zeptocore-screen` builds enable the transport
automatically. Both also support `ZEPTOCORE_VISUALIZER=ON`. No SDK upgrade,
clock change, SD-card migration or external protocol change is required.

`core_midi_stats` exposes service duration/gaps, RX dispatch delay, clock
residence, queue occupancy, sessions, recovery and failure counters through
SWD. With `SEEK_DIAGNOSTICS=ON`, `core_midi_test_stall_us` requests one
foreground-only pause (capped at one second), and the USB overlay records
`core_usb_address_irq_max_us` and `core_usb_address_count`. Those address
measurements begin at hardware-IRQ entry; they exclude time during which
interrupts themselves were masked.

Diagnostic builds also expose `midi_test`: write command 1 for channel-16 CC
overflow/retry or command 2 for parser isolation across a real USB reconnect.
Status 1 is running, 2 is complete, and 3 is failed/timed out. Case 2 injects
six prefix packets and one terminator into the production RX queue; it does
not establish delivery of fragmented SysEx through the host's MIDI driver.
Normal-TX pauses expire within one second, and application cases time out
after ten seconds. These controls and polling counters are absent from
production firmware.

On RP2350, start `scripts/zeptocore_debug_server.py` with `--target rp2350`
and an RP2350-capable OpenOCD; `--openocd-scripts` selects its matching scripts.
The default remains RP2040. `scripts/zeptocore_midi_hardware.py` records macOS
CoreMIDI traffic and optional SWD snapshots without halting or flashing.
Its `idle`/`mixed` modes support timed captures; `faults`, `reconnect` and
`stall`/`expiry` require the matching diagnostic ELF and an existing OpenOCD RPC port.
The expiry test pauses realtime draining for 60 ms while USB service continues;
the stall test sends 512 musical packets during a 20 ms foreground pause.
Production screen builds can also be observed through their permanent MIDI,
screen and starvation counters. `--visualizer` renews a view subscription
during mixed traffic. `--allow-other-traffic` accepts extra replies, but reply
attribution is then aggregate and timing cannot be considered isolated.

Run `python3 test/midi/run.py`, `python3 test/sdk_upgrade/run.py`, and
`python3 test/screen/run.py` for host checks. The MIDI suite compiles the
actual generated completion functions against a fake USB controller and
exercises queue publication/reset races, backpressure, overload recovery,
framing, rollover, CC cache invalidation, the production RX/parser/foreground
integration and the diagnostic fault controls. `python3 test/seek_diagnostics/run.py`
also checks both RP2040 and RP2350 core names and the snapshot protocol.

Hardware acceptance artifacts, manifests and platform-specific limitations
belong with the generated firmware under `artifacts/`. RP2350 build/host-test
coverage does not establish physical display, USB or audio acceptance.


## RP2354B recovery follow-up, 2 December 2026

The CC-cache, session-parser and empty-poll regressions now pass against the
production code. The attached screen unit passed the CC overflow/retry case,
ten repeated USB reconnects, a 20 ms foreground stall with 512 incoming musical
packets, forced clock expiry, and five-minute production soaks with visualizer
OFF and ON. The ON run renewed its view subscription. The final normal screen
firmware was installed, and the user confirmed normal display/audio/pads/knobs.

Three idle/mixed repetitions per build measured empty polling at about 18.85 us
before and 2.04 us after, with 32 versus one dispatcher call per checkpoint.
All twelve timing windows and both production soaks recorded zero starvation;
the timing windows also recorded zero callback overruns. Callback means were
3–4% higher in the fixed diagnostic captures while SD read time rose across
both sets. Baseline-first ordering, concurrent MIDI traffic (retained at the
user's request), and differing diagnostic hooks prevent a causal callback
improvement/regression claim. The polling reduction itself is measured.

Local evidence, exact firmware hashes, source snapshots, rollback image and
measurement limits are recorded in `artifacts/midi-recovery-20261202/RESULTS.md`
and its `manifest.json`. RP2040 has build/host coverage, without a physical
RP2040 acceptance run in this follow-up.
