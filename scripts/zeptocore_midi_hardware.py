#!/usr/bin/env python3
"""macOS CoreMIDI/SWD acceptance. Requires an already installed, matching ELF.

Never flashes or halts a target. Fault modes require SEEK_DIAGNOSTICS and
write only the bounded test-control mailboxes. Parser prefix/terminator
injection is synthetic; reconnect and captured outgoing MIDI use real USB.
"""
import argparse
import collections
import ctypes as c
import json
from pathlib import Path
import shutil
import statistics
import sys
import time

from zeptocore_debug import summarize
from zeptocore_debug_protocol import DeviceReader, ElfImage, OpenOcdRpc

STATS = "services max_service_us max_service_gap_us tx_packets rx_packets rejected expired_clocks recoveries rx_high_water tx_high_water realtime_high_water max_dispatch_us max_clock_residence_us sessions init_failures oversized foreground_stalls".split()


class CoreMidi:
    def __init__(self):
        if sys.platform != "darwin":
            raise RuntimeError("This driver uses macOS CoreMIDI")
        self.m = m = c.CDLL('/System/Library/Frameworks/CoreMIDI.framework/CoreMIDI')
        self.cf = cf = c.CDLL('/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation')
        cf.CFStringCreateWithCString.argtypes = [c.c_void_p, c.c_char_p, c.c_uint32]
        cf.CFStringCreateWithCString.restype = c.c_void_p
        cf.CFStringGetCString.argtypes = [c.c_void_p, c.c_void_p, c.c_long, c.c_uint32]
        cf.CFRelease.argtypes = [c.c_void_p]
        cf.CFRunLoopRunInMode.argtypes = [c.c_void_p, c.c_double, c.c_bool]
        self.mode = c.c_void_p.in_dll(cf, 'kCFRunLoopDefaultMode')
        m.MIDIClientCreate.argtypes = [c.c_void_p, c.c_void_p, c.c_void_p, c.POINTER(c.c_uint32)]
        for method in ('MIDIGetNumberOfSources', 'MIDIGetNumberOfDestinations'):
            getattr(m, method).restype = c.c_size_t
        for method in ('MIDIGetSource', 'MIDIGetDestination'):
            getattr(m, method).argtypes = [c.c_size_t]
            getattr(m, method).restype = c.c_uint32
        m.MIDIObjectGetStringProperty.argtypes = [c.c_uint32, c.c_void_p, c.POINTER(c.c_void_p)]
        readproc = c.CFUNCTYPE(None, c.c_void_p, c.c_void_p, c.c_void_p)
        m.MIDIInputPortCreate.argtypes = [c.c_uint32, c.c_void_p, readproc, c.c_void_p, c.POINTER(c.c_uint32)]
        m.MIDIOutputPortCreate.argtypes = [c.c_uint32, c.c_void_p, c.POINTER(c.c_uint32)]
        m.MIDIPortConnectSource.argtypes = [c.c_uint32, c.c_uint32, c.c_void_p]
        m.MIDIPortDisconnectSource.argtypes = [c.c_uint32, c.c_uint32]
        m.MIDIPacketListInit.argtypes = [c.c_void_p]
        m.MIDIPacketListInit.restype = c.c_void_p
        m.MIDIPacketListAdd.argtypes = [c.c_void_p, c.c_size_t, c.c_void_p, c.c_uint64, c.c_size_t, c.c_void_p]
        m.MIDIPacketListAdd.restype = c.c_void_p
        m.MIDISend.argtypes = [c.c_uint32, c.c_uint32, c.c_void_p]
        self.client, self.port, self.out = c.c_uint32(), c.c_uint32(), c.c_uint32()
        self.counts, self.sent = collections.Counter(), collections.Counter()
        self.frames, self.events, self.clock_times = [], [], []
        self.frame, self.pending = bytearray(), bytearray()
        self.status = 0
        self.sources, self.destination, self.transitions = set(), 0, []

        @readproc
        def receive(packet_list, context, connection):
            try:
                count, packet = c.c_uint32.from_address(packet_list).value, packet_list + 4
                for _ in range(count):
                    length = c.c_uint16.from_address(packet + 8).value
                    for byte in c.string_at(packet + 10, length):
                        self.feed(byte)
                    self.counts['packets'] += 1
                    self.counts['bytes'] += length
                    packet += (10 + length + 3) // 4 * 4
            except Exception:
                self.counts['parse_errors'] += 1
        self.callback = receive
        self.create(m.MIDIClientCreate, self.client, 'Zeptocore acceptance', None, None)
        self.create(m.MIDIInputPortCreate, self.port, 'Zeptocore input', self.client, receive, None)
        self.create(m.MIDIOutputPortCreate, self.out, 'Zeptocore output', self.client)
        self.refresh()

    def create(self, method, result, label, *args):
        name = self.cf.CFStringCreateWithCString(None, label.encode(), 0x08000100)
        try:
            if method == self.m.MIDIClientCreate:
                status = method(name, *args, c.byref(result))
            else:
                status = method(args[0], name, *args[1:], c.byref(result))
            if status:
                raise RuntimeError(f'{label}: CoreMIDI status {status}')
        finally:
            self.cf.CFRelease(name)

    def endpoints(self, source):
        m = self.m
        count = m.MIDIGetNumberOfSources if source else m.MIDIGetNumberOfDestinations
        get = m.MIDIGetSource if source else m.MIDIGetDestination
        key = c.c_void_p.in_dll(m, 'kMIDIPropertyDisplayName')
        found = []
        for i in range(count()):
            endpoint, name = get(i), c.c_void_p()
            if m.MIDIObjectGetStringProperty(endpoint, key, c.byref(name)) == 0:
                try:
                    buffer = c.create_string_buffer(1024)
                    self.cf.CFStringGetCString(name, buffer, 1024, 0x08000100)
                    if 'zeptocore' in buffer.value.decode().lower():
                        found.append(endpoint)
                finally:
                    self.cf.CFRelease(name)
        if len(found) > 1:
            raise RuntimeError('Multiple Zeptocore endpoints; disconnect the other unit')
        return set(found)

    def refresh(self):
        sources, destinations = self.endpoints(True), self.endpoints(False)
        if sources != self.sources:
            for endpoint in self.sources - sources:
                self.m.MIDIPortDisconnectSource(self.port, endpoint)
            for endpoint in sources - self.sources:
                if self.m.MIDIPortConnectSource(self.port, endpoint, None):
                    raise RuntimeError('Could not connect Zeptocore MIDI source')
            self.transitions.append([time.monotonic(), bool(sources)])
            self.sources = sources
            self.frame.clear(); self.pending.clear(); self.status = 0
        self.destination = next(iter(destinations), 0)

    def feed(self, byte):
        now = time.monotonic()
        if byte >= 0xf8:
            self.counts[hex(byte)] += 1
            if byte == 0xf8: self.clock_times.append(now)
            return
        if byte == 0xf0:
            if self.frame: self.counts['malformed_frames'] += 1
            self.frame = bytearray([byte]); self.pending.clear(); self.status = 0
        elif self.frame:
            self.frame.append(byte)
            if byte == 0xf7:
                self.frames.append(bytes(self.frame)); self.frame.clear()
            elif byte >= 0x80:
                self.counts['malformed_frames'] += 1; self.frame.clear()
        elif byte >= 0x80:
            self.status = byte; self.pending.clear()
        elif self.status:
            self.pending.append(byte)
            length = 1 if self.status >> 4 in (0xc, 0xd) else 2
            if len(self.pending) == length:
                self.events.append([now, self.status, *self.pending]); self.pending.clear()

    def send(self, data):
        if not self.destination: raise RuntimeError('Zeptocore MIDI destination missing')
        buffer, data = c.create_string_buffer(4096), c.create_string_buffer(data)
        packet = self.m.MIDIPacketListInit(buffer)
        if not self.m.MIDIPacketListAdd(buffer, 4096, packet, 0, len(data.raw) - 1, data):
            raise RuntimeError('MIDI packet too large')
        if self.m.MIDISend(self.out, self.destination, buffer):
            raise RuntimeError('CoreMIDI send failed')

    def query(self, operation):
        self.send(b'\xf0core_cmd=1,' + operation.encode() + b'\xf7')
        self.sent[operation] += 1

    def pump(self, seconds=0.01):
        self.cf.CFRunLoopRunInMode(self.mode, seconds, False)
        self.refresh()

    def close(self):
        self.m.MIDIPortDispose(self.out); self.m.MIDIPortDispose(self.port)
        self.m.MIDIClientDispose(self.client)

    def summary(self):
        responses = collections.Counter(frame[1:-1].split(b'=')[0].decode(errors='replace') for frame in self.frames)
        intervals = [(b-a)*1000 for a, b in zip(self.clock_times, self.clock_times[1:])]
        return dict(sent=dict(self.sent), received=dict(self.counts), response_types=dict(responses),
                    host_clock_interval_ms=dict(median=statistics.median(intervals), maximum=max(intervals)) if intervals else None,
                    endpoint_transitions=self.transitions, events=self.events)


def read_symbol(rpc, elf, name):
    address, size = elf.symbols[name]
    if size % 4 or not 0 < size <= 256 or not 0x20000000 <= address < address + size <= 0x20080000:
        raise ValueError('Expected a bounded SRAM observation symbol')
    return rpc.read(address, size // 4)


def write_symbol(rpc, elf, name, value, word=0):
    address, size = elf.symbols[name]
    if not 0x20000000 <= address < address + size <= 0x20080000:
        raise ValueError('Expected an SRAM test-control symbol')
    if not 0 <= word < size // 4: raise ValueError('Invalid symbol word')
    rpc.write_request(address + word*4, [value])


def observe(rpc, elf):
    return dict(at=time.monotonic(), stats=dict(zip(STATS, read_symbol(rpc, elf, 'core_midi_stats'))),
                polling=read_symbol(rpc, elf, 'midi_test') if 'midi_test' in elf.symbols else None,
                starvation=read_symbol(rpc, elf, 'zeptocore_starvation_witness')[0] if 'zeptocore_starvation_witness' in elf.symbols else None,
                screen=read_symbol(rpc, elf, 'screen_status') if 'screen_status' in elf.symbols else None,
                usb_address={name: read_symbol(rpc, elf, name)[0] for name in
                             ('core_usb_address_irq_max_us', 'core_usb_address_count') if name in elf.symbols})


def fault(midi, rpc, elf, case):
    start, events, frames = time.monotonic(), len(midi.events), len(midi.frames)
    before = read_symbol(rpc, elf, 'midi_test')
    write_symbol(rpc, elf, 'midi_test', case)
    while True:
        midi.pump()
        state = read_symbol(rpc, elf, 'midi_test')
        if state[1] == 3: raise RuntimeError(f'Firmware diagnostic case {case} failed: {state}')
        if state[0] == 0 and state[1] == 2: break
        if time.monotonic()-start > 12: raise RuntimeError(f'Diagnostic case {case} timed out: {state}')
    until = time.monotonic()+0.5
    while time.monotonic() < until: midi.pump()
    if case == 1:
        channel = [event[1:] for event in midi.events[events:] if event[1] & 15 == 15]
        if channel != [[0xbf, 123, 0], [0xbf, 119, 64]]:
            raise RuntimeError(f'Unexpected overflow recovery/retry on wire: {channel}')
    else:
        if state[8] != before[8] or state[9] == before[9]:
            raise RuntimeError('Old command executed across reconnect')
        midi.query('hello')
        until = time.monotonic()+3
        while b'\xf0core_caps=1\xf7' not in midi.frames[frames:] and time.monotonic() < until: midi.pump()
        if b'\xf0core_caps=1\xf7' not in midi.frames[frames:]:
            raise RuntimeError('Fresh command failed after reconnect')
    return dict(case=case, elapsed=time.monotonic()-start, state=state,
                injected_rx_packets=7 if case == 2 else 0)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--mode', choices=('idle', 'mixed', 'faults', 'reconnect', 'stall', 'expiry'), default='mixed')
    parser.add_argument('--seconds', type=float, default=60)
    parser.add_argument('--cycles', type=int, default=10)
    parser.add_argument('--visualizer', action='store_true', help='Renew the view subscription during mixed traffic')
    parser.add_argument('--allow-other-traffic', action='store_true', help='Allow unsolicited replies; request/reply attribution is aggregate')
    parser.add_argument('--elf', type=Path)
    parser.add_argument('--rpc-port', type=int)
    parser.add_argument('--target', choices=('rp2040', 'rp2350'), default='rp2350')
    parser.add_argument('--out', type=Path, required=True)
    args = parser.parse_args()
    if args.seconds <= 0 or args.cycles < 1: parser.error('--seconds must be positive and --cycles at least one')
    if bool(args.elf) != bool(args.rpc_port): parser.error('--elf and --rpc-port must be supplied together')
    if args.mode in ('faults', 'reconnect', 'stall', 'expiry') and not args.elf: parser.error('Fault modes require SWD and a diagnostic ELF')
    args.out.mkdir(parents=True, exist_ok=False)
    midi, rpc, snapshots, observations, reader = CoreMidi(), None, [], [], None
    result = {'mode': args.mode, 'requested_seconds': args.seconds}
    if args.allow_other_traffic:
        result['traffic_limitation'] = 'Other senders remain active; reply totals cannot uniquely attribute individual requests and timing is not isolated.'
    try:
        deadline = time.monotonic()+5
        while not midi.sources or not midi.destination:
            if time.monotonic() > deadline: raise RuntimeError('Zeptocore endpoints did not appear')
            midi.pump()
        if args.elf:
            elf = ElfImage(args.elf); rpc = OpenOcdRpc(args.rpc_port, target=args.target)
            if 'zeptocore_diag' in elf.symbols:
                reader = DeviceReader(elf, rpc); reader.validate()
            else:
                rpc.running()
            shutil.copy2(args.elf, args.out/'firmware.elf')
            result['elf_sha256'] = elf.sha256
        if args.mode in ('faults', 'reconnect'):
            if not reader: raise RuntimeError('Fault controls require diagnostic firmware')
            result['cases'] = [fault(midi, rpc, elf, case) for case in
                               ([1, 2] if args.mode == 'faults' else [2]*args.cycles)]
        elif args.mode in ('stall', 'expiry'):
            if not reader: raise RuntimeError('Fault controls require diagnostic firmware')
            before = dict(zip(STATS, read_symbol(rpc, elf, 'core_midi_stats')))
            if args.mode == 'stall':
                write_symbol(rpc, elf, 'core_midi_test_stall_us', 20000)
                midi.send(bytes([0x90, 48, 100, 0x80, 48, 0])*256)
            else:
                write_symbol(rpc, elf, 'core_midi_test_pause_realtime_us', 60000)
            until = time.monotonic()+3
            while time.monotonic() < until: midi.pump()
            after = dict(zip(STATS, read_symbol(rpc, elf, 'core_midi_stats')))
            if args.mode == 'stall' and after['foreground_stalls']-before['foreground_stalls'] != 1:
                raise RuntimeError('Foreground stall was not consumed')
            if args.mode == 'stall' and after['rx_packets']-before['rx_packets'] < 512:
                raise RuntimeError('Flood did not drain after foreground stall')
            if args.mode == 'expiry' and after['expired_clocks'] <= before['expired_clocks']:
                raise RuntimeError('Realtime pause did not expire old clocks')
            result.update(before=before, after=after)
        else:
            start = time.monotonic(); next_message = start; next_snapshot = start; iteration = 0
            with (args.out/'snapshots.jsonl').open('w') as capture:
                while time.monotonic()-start < args.seconds:
                    now = time.monotonic()
                    if args.mode == 'mixed' and now >= next_message:
                        midi.query(('hello', 'version', 'info')[iteration % 3])
                        if iteration % 4 == 0:
                            midi.send(bytes([0x90, 48, 100, 0x80, 48, 0])); midi.sent['note_pairs'] += 1
                            if args.visualizer: midi.query('view')
                        iteration += 1; next_message += 0.25
                    if rpc and now >= next_snapshot:
                        if reader:
                            snap = reader.snapshot(); snapshots.append(snap)
                            capture.write(json.dumps(snap)+'\n'); capture.flush()
                        observations.append(observe(rpc, elf))
                        next_snapshot += 1
                    midi.pump()
                until = time.monotonic()+0.5
                while time.monotonic() < until: midi.pump()
                if rpc:
                    if reader:
                        snap = reader.snapshot(); snapshots.append(snap); capture.write(json.dumps(snap)+'\n')
                    observations.append(observe(rpc, elf))
            if rpc:
                (args.out/'observations.json').write_text(json.dumps(observations, indent=2)+'\n')
                if reader:
                    result['diagnostics'] = summarize(snapshots)
                    if not result['diagnostics'].get('valid'): raise RuntimeError('Invalid diagnostic capture')
                    if result['diagnostics']['starvation_count'] != 0: raise RuntimeError('Audio starvation during normal workload')
                if observations[0]['starvation'] is not None:
                    result['starvation_witness_delta'] = observations[-1]['starvation']-observations[0]['starvation']
                    if result['starvation_witness_delta'] != 0: raise RuntimeError('Audio starvation witness increased')
                if observations[0]['screen'] and observations[-1]['screen'][1] != observations[0]['screen'][1]:
                    raise RuntimeError('Screen transfer failures increased')
                for key in ('rejected', 'expired_clocks', 'recoveries', 'init_failures'):
                    if observations[-1]['stats'][key] != observations[0]['stats'][key]:
                        raise RuntimeError(f'Transport counter increased during normal workload: {key}')
            responses = midi.summary()['response_types']
            for op, response in [('hello', 'core_caps'), ('version', 'version'), ('info', 'info')]:
                received = responses.get(response, 0)
                if received < midi.sent[op] or (not args.allow_other_traffic and received != midi.sent[op]):
                    raise RuntimeError(f'Reply count mismatch for {op}: sent {midi.sent[op]}, received {responses.get(response, 0)}')
            if args.visualizer and responses.get('view', 0) < midi.sent['view']:
                raise RuntimeError('Visualizer subscription did not produce expected views')
            if len(midi.clock_times) < args.seconds*10: raise RuntimeError('Sustained outgoing MIDI clock missing')
        if midi.counts['parse_errors'] or midi.counts['malformed_frames'] or midi.frame:
            raise RuntimeError('Malformed/incomplete outgoing MIDI frame')
        result['passed'] = True
    except Exception as error:
        result.update(passed=False, error=str(error))
        raise
    finally:
        midi.close()  # Freeze callbacks before serializing the final evidence.
        result['midi'] = midi.summary()
        (args.out/'midi-frames.json').write_text(json.dumps([frame.hex() for frame in midi.frames])+'\n')
        (args.out/'midi-clock-times.json').write_text(json.dumps(midi.clock_times)+'\n')
        (args.out/'result.json').write_text(json.dumps(result, indent=2)+'\n')
        if snapshots: (args.out/'summary.json').write_text(json.dumps(summarize(snapshots), indent=2)+'\n')
        if rpc: rpc.close()
        print(json.dumps({k: v for k, v in result.items() if k not in ('midi', 'diagnostics')}), flush=True)


if __name__ == '__main__':
    main()
