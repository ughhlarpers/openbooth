"""Measure the production WAV and MP3 decoders without opening audio or MIDI."""
import argparse
import array
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import sys
import wave


def digest(data):
    return hashlib.sha256(data).hexdigest()


def write_reference(path):
    rate = 44100
    samples = bytearray()
    for frame in range(rate * 2):
        left = round(6400 * math.sin(2 * math.pi * 440 * frame / rate))
        right = round(4100 * math.sin(2 * math.pi * 660 * frame / rate))
        samples.extend(struct.pack("<hh", left, right))
    with wave.open(str(path), "wb") as output:
        output.setparams((2, 2, rate, 0, "NONE", "not compressed"))
        output.writeframes(samples)


def measure(executable, source, output, environment):
    report = output / (source.suffix[1:] + ".json")
    process = subprocess.run(
        [str(executable), "--decode-file-test", str(source), str(report)],
        env=environment, timeout=30, check=False,
    )
    result = json.loads(report.read_text(encoding="utf-8"))
    if process.returncode or result["status"] != "PASS":
        raise RuntimeError(f"{source.suffix} decode failed: {result}")
    assert result["audioDeviceOpened"] is False and result["midiDeviceOpened"] is False
    assert result["channels"] == 2 and result["rate"] == 44100
    assert result["sourceIdentity"] == digest(source.read_bytes())
    frames = result["frames"]
    pcm = report.with_suffix(".f32").read_bytes()
    assert digest(pcm) == result["pcmSHA256"] and len(pcm) == frames * 8
    samples = array.array("f")
    samples.frombytes(pcm)
    if sys.byteorder != "little":
        samples.byteswap()
    assert all(map(math.isfinite, samples))
    channels = [samples[:frames], samples[frames:]]
    result["rms"] = [math.sqrt(math.fsum(x * x for x in channel) / frames) for channel in channels]
    result["firstAbove001"] = [
        next(i for i, value in enumerate(channel) if abs(value) > 0.01) for channel in channels
    ]
    assert result["rms"][0] > 0.12 and result["rms"][1] > 0.07
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    output = args.out.resolve()
    output.mkdir(parents=True, exist_ok=False)
    executable = args.exe.resolve(strict=True)
    environment = {**os.environ, "SYZYGY_NATIVE_PREVIEW_HOME": str(output / "profile")}
    reference = output / "reference.wav"
    write_reference(reference)
    # Synthetic stereo tones encoded from write_reference with FFmpeg 9.0.2:
    # ffmpeg -i reference.wav -c:a libmp3lame -b:a 192k stereo-tones.mp3
    compressed = Path(__file__).resolve().parent / "fixtures" / "stereo-tones.mp3"
    wav = measure(executable, reference, output, environment)
    mp3 = measure(executable, compressed, output, environment)
    assert wav["frames"] == 88200 and wav["firstAbove001"] == [1, 1]
    evidence = {
        "status": "PASS",
        "scope": "Per-platform decoder measurements; cross-platform equality is not asserted",
        "platform": sys.platform,
        "executableSHA256": digest(executable.read_bytes()),
        "wav": wav,
        "mp3": mp3,
        "mp3ExtraDecodedFrames": mp3["frames"] - wav["frames"],
        "mp3OnsetOffsetFrames": [
            actual - expected for actual, expected in zip(mp3["firstAbove001"], wav["firstAbove001"])
        ],
    }
    (output / "result.json").write_text(json.dumps(evidence, indent=2), encoding="utf-8")
    print(json.dumps(evidence, indent=2))


if __name__ == "__main__":
    main()
