"""Check the finalized stereo WAVs from device-free recorder lifecycle probes."""

import argparse
import importlib
import json
import math
import os
from pathlib import Path
import struct
import subprocess

stereo_data = importlib.import_module("recording-folder-acceptance").stereo_data


def verify_take(path, *, interrupted=False):
    with path.open("rb") as stream:
        header = stream.read(12)
    assert len(header) == 12 and struct.unpack_from("<I", header, 4)[0] == path.stat().st_size - 8, path
    samples = stereo_data(path)
    frames = 4 if interrupted else 1000
    assert len(samples) == frames * 2, (path, len(samples))
    for i in range(frames):
        left = .125 if interrupted else i * .0001
        assert math.isclose(samples[2 * i], left, abs_tol=1e-7), (path, i, "left")
        assert math.isclose(samples[2 * i + 1], -2 * left, abs_tol=1e-7), (path, i, "right")
    return frames


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    exe, out = args.exe.resolve(strict=True), args.out.resolve()
    out.mkdir(parents=True)
    cases = {
        "stop-boundary": ("stopped-prefix.wav",),
        "source-failure": ("interrupted.wav", "retry.wav", "direct-stop.wav"),
        "lifecycle": ("stop-audio.wav", "close-app.wav"),
    }
    results = {}
    for case, files in cases.items():
        folder = out / case
        folder.mkdir()
        report_path = folder / "result.json"
        env = dict(os.environ, SYZYGY_NATIVE_PREVIEW_HOME=str(folder / "profile"))
        subprocess.run([str(exe), f"--recording-{case}-test", str(report_path)],
                       env=env, check=True, timeout=25, creationflags=subprocess.CREATE_NO_WINDOW)
        report = json.loads(report_path.read_bytes())
        assert report["status"] == "PASS" and report["simulation"] is True, report
        assert report["audioDeviceOpened"] is False, report
        results[case] = {name: verify_take(folder / name, interrupted=name == "interrupted.wav")
                         for name in files}

    result = {"status": "PASS", "audioDeviceOpened": False, "verifiedStereoFrames": results}
    (out / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
