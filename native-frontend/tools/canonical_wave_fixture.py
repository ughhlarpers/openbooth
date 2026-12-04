"""Test an existing room-compatible WAV representation of decoded Float32 audio."""

from hashlib import sha256
import json
import os
from pathlib import Path
import struct
import subprocess


def decode(exe, source, report, *, disable_media_foundation=False):
    environment = os.environ.copy()
    if disable_media_foundation:
        environment["SYZYGY_DISABLE_MEDIA_FOUNDATION"] = "1"
    subprocess.run([str(exe), "--decode-file-test", str(source), str(report)],
                   env=environment, timeout=30, check=True)
    data = json.loads(report.read_text(encoding="utf-8"))
    pcm = report.with_suffix(".f32")
    assert data["status"] == "PASS" and data["audioDeviceOpened"] is False, data
    digest = sha256()
    with pcm.open("rb") as stream:
        for block in iter(lambda: stream.read(65536), b""):
            digest.update(block)
    assert digest.hexdigest() == data["pcmSHA256"], data
    return data, pcm


def write_wave(pcm: Path, destination: Path, frames: int, rate: int, channels: int):
    frame_bytes = 4 * channels
    data_bytes = frame_bytes * frames
    assert 0 < frames <= 100_000_000 and channels in (1, 2) and 8000 <= rate <= 384000
    assert pcm.stat().st_size == data_bytes
    # The transfer protocol limits the whole file to 512 MiB.
    assert data_bytes + 56 <= 512 * 1024 * 1024
    with pcm.open("rb") as first, pcm.open("rb") as second, destination.open("xb") as wave:
        wave.write(struct.pack("<4sI4s4sIHHIIHH4sII4sI",
                               b"RIFF", 48 + data_bytes, b"WAVE", b"fmt ", 16,
                               3, channels, rate, frame_bytes * rate, frame_bytes, 32,
                               b"fact", 4, frames, b"data", data_bytes))
        if channels == 2:
            second.seek(frames * 4)
        for offset in range(0, frames, 16_384):
            size = 4 * min(16_384, frames - offset)
            left = first.read(size)
            assert len(left) == size
            if channels == 1:
                wave.write(left)
                continue
            right = second.read(size)
            assert len(right) == size
            interleaved = bytearray(2 * size)
            for byte in range(4):
                interleaved[byte::8] = left[byte::4]
                interleaved[byte + 4::8] = right[byte::4]
            wave.write(interleaved)


def canonical_wave(exe, source, destination):
    decoded, pcm = decode(exe, source, destination.with_suffix(".m4a.json"))
    write_wave(pcm, destination, decoded["frames"], int(decoded["rate"]), decoded["channels"])
    round_trip, _ = decode(exe, destination, destination.with_suffix(".wav.json"),
                           disable_media_foundation=True)
    for field in ("frames", "rate", "channels", "pcmSHA256"):
        assert round_trip[field] == decoded[field], (field, decoded, round_trip)
    return dict(frames=decoded["frames"], rate=decoded["rate"], channels=decoded["channels"],
                decodedSHA256=decoded["pcmSHA256"], audioIdentity=round_trip["sourceIdentity"],
                m4aBytes=source.stat().st_size, waveBytes=destination.stat().st_size,
                byteExactPCM=True)
