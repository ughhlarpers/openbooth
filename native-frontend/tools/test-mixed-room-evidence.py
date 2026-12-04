"""Negative controls for the portable room acceptance tool."""

import importlib
from pathlib import Path
import struct
import tempfile
import unittest
import wave


room = importlib.import_module("mixed-room-acceptance")


class RoomEvidenceTests(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.root = Path(scratch.name)
        self.wav = self.root / "capture.wav"
        self.frames = 48000
        self.report = dict(status="PASS", droppedFrames=0, rejectedFrames=0, takeIncomplete=False,
                           lossCountKnown=True, acceptedFrames=self.frames, writtenFrames=self.frames)

    def write_recording(self, mutate=lambda frames: None):
        frames = [(0.125, -0.125)] * self.frames
        mutate(frames)
        data = b"".join(struct.pack("<ff", *frame) for frame in frames)
        fmt = struct.pack("<4sIHHIIHH", b"fmt ", 16, 3, 2, 48000, 384000, 8, 32)
        self.wav.write_bytes(struct.pack("<4sI4s", b"RIFF", 36 + len(data), b"WAVE")
                             + fmt + struct.pack("<4sI", b"data", len(data)) + data)

    def test_rejects_short_one_channel_dropout_near_end(self):
        end = self.frames - 73
        self.write_recording()
        report = room.wav_evidence(self.wav, self.report, reconnect_span=(0, end))
        self.assertEqual(report["frames"], self.frames)
        self.write_recording(lambda frames: frames.__setitem__(slice(end - 480, end), [(0.125, 0)] * 480))
        with self.assertRaises(AssertionError):
            room.wav_evidence(self.wav, self.report, reconnect_span=(0, end))

    def test_rejects_unfinalized_container(self):
        self.write_recording()
        with self.wav.open("r+b") as wav:
            wav.seek(4)
            wav.write(struct.pack("<I", 0))
        with self.assertRaises(AssertionError):
            room.wav_evidence(self.wav, self.report)

    def test_rejects_nonzero_rejected_frames(self):
        self.write_recording()
        with self.assertRaises(AssertionError):
            room.wav_evidence(self.wav, {**self.report, "rejectedFrames": 480})

    def test_fixture_identity_is_unique_without_changing_pcm_format_or_size(self):
        first, second = self.root / "first.wav", self.root / "second.wav"
        left, right = room.fixture(first, 1), room.fixture(second, 1)
        self.assertNotEqual(left["identity"], right["identity"])
        self.assertEqual(left["bytes"], right["bytes"])
        with wave.open(str(first), "rb") as a, wave.open(str(second), "rb") as b:
            self.assertEqual(a.getparams(), b.getparams())
            self.assertEqual(a.getnframes(), 24000)
            a.setpos(64)
            b.setpos(64)
            self.assertEqual(a.readframes(24000), b.readframes(24000))

    def test_recovery_requires_programme_evidence_from_both_booths(self):
        samples = [dict(sessionMs=100 * i, nativePosition=i / 10, rate=1, carrier="relay")
                   for i in range(5)]
        recovery = dict(guestIsAuthority=True, sharedFader=.91, samples=samples, reconnectMs=500)
        common = dict(status="PASS", track=dict(identity="fixture", bytes=44), analysisHash="analysis",
                      gridBpm=120, gridOrigin=0, path="relay", samples=samples, recovery=recovery,
                      transport=dict(bulk=dict(directBytes=0, relayBytes=44)))
        host, guest, out = (self.root / name for name in ("host.json", "guest.json", "comparison.json"))
        span = dict(frames=480, windowFrames=480, windows=1, minimumChannelRms=[.1, .1])
        room.write(host, dict(common, role="host", programme=dict(rate=48000, reconnectSpan=span)))
        room.write(guest, dict(common, role="guest", programme=dict(rate=48000, reconnectSpan=span)))
        room.compare(host, guest, out, expect_recovery=True)
        self.assertEqual(room.read(out)["status"], "PASS")
        for invalid in (dict(rate=48000), dict(rate=48000, reconnectSpan=dict(frames=480, minimumWindowRms=.1))):
            with self.subTest(programme=invalid):
                room.write(guest, dict(common, role="guest", programme=invalid))
                with self.assertRaisesRegex(AssertionError, "guest is missing 10 ms stereo programme evidence"):
                    room.compare(host, guest, self.root / "invalid.json", expect_recovery=True)


if __name__ == "__main__":
    unittest.main()
