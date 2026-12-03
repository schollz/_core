import collections
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))
from zeptocore_midi_hardware import CoreMidi


class MidiCaptureTests(unittest.TestCase):
    def setUp(self):
        self.midi = CoreMidi.__new__(CoreMidi)
        self.midi.counts = collections.Counter()
        self.midi.frames, self.midi.events, self.midi.clock_times = [], [], []
        self.midi.frame, self.midi.pending = bytearray(), bytearray()
        self.midi.status = 0

    def feed(self, data):
        for byte in data:
            self.midi.feed(byte)

    def test_fragmented_sysex_and_interleaved_realtime(self):
        self.feed(b"\xf0core_")
        self.feed(b"\xf8caps=1\xf7\xfa\xfc")
        self.assertEqual(self.midi.frames, [b"\xf0core_caps=1\xf7"])
        self.assertEqual(self.midi.counts['0xf8'], 1)
        self.assertFalse(self.midi.frame)
        self.assertFalse(self.midi.counts['malformed_frames'])

    def test_cc_wire_order_across_fragments_and_running_status(self):
        self.feed(bytes([0xbf, 123]))
        self.feed(bytes([0xf8, 0, 119, 64]))
        self.assertEqual([event[1:] for event in self.midi.events],
                         [[0xbf, 123, 0], [0xbf, 119, 64]])

    def test_abandoned_frame_is_reported(self):
        self.feed(b"\xf0broken\xf0new\xf7")
        self.assertEqual(self.midi.counts['malformed_frames'], 1)
        self.assertEqual(self.midi.frames, [b"\xf0new\xf7"])


if __name__ == '__main__':
    unittest.main()
