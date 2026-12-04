"""Exercise local cue edits through real desktop relaunches on generated audio."""

import argparse
import array
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import sys
import wave


def generate_fixture(path, frequency):
    rate = 24000
    samples = array.array("h")
    for index in range(7 * rate):
        # Pulses at 120 BPM keep the two fixtures useful for analysis as well.
        level = 0.7 if index % (rate // 2) < rate // 20 else 0.2
        phase = 2 * math.pi * index / rate
        samples.extend((int(12000 * level * math.sin(phase * frequency)),
                        int(8000 * level * math.sin(phase * 660))))
    if sys.byteorder != "little":
        samples.byteswap()
    with wave.open(str(path), "wb") as output:
        output.setparams((2, 2, rate, 0, "NONE", "not compressed"))
        output.writeframes(samples.tobytes())


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run(executable, out, name, audio, profile, mode):
    report_file = out / f"{name}.json"
    env = {**os.environ, "SYZYGY_NATIVE_PREVIEW_HOME": str(profile)}
    process = subprocess.run(
        [str(executable), "--solo-cue-test", str(report_file), str(audio), mode],
        env=env, timeout=40, creationflags=subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0
    )
    report = json.loads(report_file.read_text(encoding="utf-8")) if report_file.is_file() else {}
    if (process.returncode != 0 or report.get("status") != "PASS"
            or report.get("audioDeviceOpened") is not False
            or report.get("sameProcessReload") is not (mode == "edit")):
        raise RuntimeError(f"{name} failed (exit {process.returncode}): {report}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    args = parser.parse_args()
    executable, out = args.exe.resolve(strict=True), args.out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    original, renamed, other = (out / name for name in ("original.wav", "renamed.wav", "other.wav"))
    generate_fixture(original, 440)
    generate_fixture(other, 330)
    shutil.copyfile(original, renamed)
    initial_hash, other_hash = digest(original), digest(other)
    profile = out / "profile"

    run(executable, out, "edit-and-reload", original, profile, "edit")
    slots = profile / "SyzygyNativePreview" / "solo-cues-v1" / initial_hash
    saved, deleted = slots / "1.json", slots / "2.json"
    saved_digest, deleted_digest = digest(saved), digest(deleted)
    if json.loads(saved.read_text(encoding="utf-8"))["cue"]["timeSec"] != 4.125:
        raise RuntimeError("The saved cue does not match the requested location")
    if json.loads(deleted.read_text(encoding="utf-8")) != {"cue": None}:
        raise RuntimeError("The deletion was not persisted")

    run(executable, out, "renamed-after-restart", renamed, profile, "read")
    invalid = {"cue": {"timeSec": 99, "comment": "Bad location", "color": {"r": 3, "g": 8, "b": 13}}}
    (slots / "3.json").write_text(json.dumps(invalid), encoding="utf-8")
    run(executable, out, "invalid-slot-ignored", renamed, profile, "read")
    run(executable, out, "different-track", other, profile, "edit")
    run(executable, out, "different-profile", original, out / "other-profile", "edit")

    if digest(original) != initial_hash or digest(renamed) != initial_hash or digest(other) != other_hash:
        raise RuntimeError("Source audio changed during the Solo cue test")
    if digest(saved) != saved_digest or digest(deleted) != deleted_digest:
        raise RuntimeError("A different profile or track modified the original cue edits")
    result = {
        "status": "PASS", "audioDeviceOpened": False,
        "checks": ["edit and reload", "renamed file after restart", "out-of-range slot ignored",
                   "different audio identity isolated", "different profile isolated", "source audio unchanged"],
    }
    (out / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
