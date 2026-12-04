"""Verify the recording folder using two isolated native application launches."""

import argparse
import array
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import sys


def stereo_data(path):
    with path.open("rb") as source:
        assert source.read(4) == b"RIFF"
        source.read(4)
        assert source.read(4) == b"WAVE"
        format_checked = False
        while header := source.read(8):
            tag, size = struct.unpack("<4sI", header)
            if tag == b"fmt ":
                fmt = source.read(size)
                codec, channels, rate, _, block, bits = struct.unpack_from("<HHIIHH", fmt)
                assert (channels, rate, block, bits) == (2, 48000, 8, 32)
                assert codec == 3 or (codec == 0xfffe and fmt[24:26] == b"\x03\0")
                format_checked = True
            elif tag == b"data":
                assert format_checked and size % 8 == 0
                samples = array.array("f")
                samples.fromfile(source, size // 4)
                if sys.byteorder != "little":
                    samples.byteswap()
                return samples
            else:
                source.seek(size, os.SEEK_CUR)
            source.seek(size % 2, os.SEEK_CUR)
    raise AssertionError("Recording has no audio payload")


def run(executable, report, action, environment):
    subprocess.run([str(executable), "--recording-folder-test", str(report), action],
                   check=True, timeout=25, env=environment)
    result = json.loads(report.read_bytes())
    assert result["status"] == "PASS" and result["audioDeviceOpened"] is False, result
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    args = parser.parse_args()
    executable, out = args.exe.resolve(strict=True), args.out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    environment = dict(os.environ, SYZYGY_NATIVE_PREVIEW_HOME=str(out / "profile"))
    exercise = run(executable, out / "exercise.json", "exercise", environment)
    for key in ("openingErrorPreservesPlayback", "folderChangeLockedDuringTake", "defaultResetKeepsLastTake",
                "priorTakeVisibleAfterFailure", "priorTakeBytesUnchanged", "newOpeningErrorVisible",
                "missingFinalFileReported", "shortFinalFileReported", "retryAfterFinalizationFailure"):
        assert exercise[key] is True, exercise
    restored = run(executable, out / "reload.json", "reload", environment)
    folder = out / "chosen-takes"
    assert Path(restored["restoredFolder"]) == folder
    take = Path(exercise["take"])
    assert take.parent == folder
    samples = stereo_data(take)
    assert all(math.isfinite(value) for value in samples)
    frames = len(samples) // 2
    recorder = exercise["recording"]
    assert recorder["status"] == "PASS" and recorder["droppedFrames"] == 0
    assert frames == recorder["acceptedFrames"] == recorder["writtenFrames"] and frames >= 24000
    rms = [math.sqrt(math.fsum(value * value for value in samples[channel::2]) / frames)
           for channel in range(2)]
    assert min(rms) > .02, rms
    missing, truncated, retry = (exercise[key] for key in ("missingReport", "truncatedReport", "retryReport"))
    assert not (folder / "unavailable-after-stop.wav").exists()
    assert len(stereo_data(folder / "detached-copy.wav")) // 2 == missing["writtenFrames"]
    truncated_file = folder / "truncated-after-stop.wav"
    with truncated_file.open("rb") as source:
        assert source.read(4) == b"RIFF"
        riff_bytes, = struct.unpack("<I", source.read(4))
        frame_bytes = 8
        assert riff_bytes + 8 - truncated_file.stat().st_size == frame_bytes
        assert riff_bytes + 8 == 104 + truncated["writtenFrames"] * frame_bytes
    assert len(stereo_data(folder / "retry-after-finalization.wav")) // 2 == retry["writtenFrames"]
    result = dict(status="PASS", restored=True, recordedFrames=frames, stereoRms=rms,
                  droppedFrames=recorder["droppedFrames"], audioDeviceOpened=False,
                  priorTakeVisibleAfterFailure=True, priorTakeBytesUnchanged=True, newOpeningErrorVisible=True,
                  missingFinalFile=missing, shortFinalFile=truncated, retryAfterFinalizationFailure=retry)
    (out / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
