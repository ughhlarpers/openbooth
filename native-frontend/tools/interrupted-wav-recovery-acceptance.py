"""Recover the PCM left beyond a native recorder's last WAV checkpoint."""
import argparse
from array import array
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import time
import wave

parser = argparse.ArgumentParser()
parser.add_argument("--exe", type=Path, required=True)
parser.add_argument("--out", type=Path, required=True)
parser.add_argument("--capture-only", action="store_true", help="Measure a baseline take without recovery")
args = parser.parse_args()
exe = args.exe.resolve(strict=True)
out = args.out.resolve()
out.mkdir(parents=True)
tools = Path(__file__).resolve().parent
flags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0


def wait_for(predicate, description):
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        try:
            if result := predicate():
                return result
        except (OSError, ValueError, KeyError, struct.error):
            pass
        time.sleep(.025)
    raise AssertionError("Timed out waiting for " + description)


def read_report(path):
    return json.loads(path.read_text(encoding="utf-8"))


def command(probe, queue, **value):
    queue.append({"id": len(queue) + 1, "command": value})
    target = probe.with_suffix(".commands.json")
    staged = target.with_suffix(".tmp")
    staged.write_text(json.dumps(queue))
    staged.replace(target)
    wait_for(lambda: read_report(probe)["commandId"] == len(queue), value["t"])


def declared_bytes(path):
    with path.open("rb") as source:
        header = source.read(104)
    assert header[:4] == b"RIFF" and header[96:100] == b"data", header[:104]
    return struct.unpack_from("<I", header, 100)[0]


def capture():
    tone = out / "tone.wav"
    samples = array("h")
    for frame in range(48000 * 5):
        samples.extend((round(11000 * math.sin(frame * math.tau * 220 / 48000)),
                        round(9000 * math.sin(frame * math.tau * 330 / 48000))))
    with wave.open(str(tone), "wb") as writer:
        writer.setparams((2, 2, 48000, 0, "NONE", "not compressed"))
        writer.writeframes(samples.tobytes())
    probe, take = out / "producer.json", out / "producer.wav"
    queue = []
    with (out / "service.log").open("w") as log:
        service = subprocess.Popen([str(exe.parent / ("node.exe" if os.name == "nt" else "node")),
                                    str(tools / "room-test-service.mjs")],
                                   stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log, creationflags=flags)
        proc = None
        try:
            url = json.loads(service.stdout.readline())["url"]
            config = out / "producer.config.json"
            config.write_text(json.dumps(dict(service=url, sourceSoftware=True, offlineSolo=True,
                                              sharedTracks=True, durationMs=30000)))
            proc = subprocess.Popen([str(exe), "--shared-mixer-probe", str(config), str(probe)], creationflags=flags,
                                    env={**os.environ, "SYZYGY_NATIVE_PREVIEW_HOME": str(out / "producer-profile")})
            wait_for(lambda: read_report(probe)["recording"] and not read_report(probe)["audioDeviceOpened"],
                     "software recording")
            command(probe, queue, t="load", source=str(tone), deck=0)
            wait_for(lambda: read_report(probe)["decks"][0]["ready"], "source deck")
            command(probe, queue, t="ui-control", path="ch0.fader", value=1)
            command(probe, queue, t="play", deck=0)
            wait_for(lambda: read_report(probe)["decks"][0]["nativePlaying"], "native playback")
            def checkpoint_has_tail():
                checkpoint = declared_bytes(take)
                return checkpoint >= 48000 * 8 and take.stat().st_size - 104 - checkpoint >= 16000 * 8
            wait_for(checkpoint_has_tail, "a completed header checkpoint and appended PCM")
            proc.kill()
            proc.wait(timeout=10)
        finally:
            if proc is not None and proc.poll() is None:
                proc.kill()
                proc.wait(timeout=10)
            service.stdin.close()
            service.wait(timeout=10)
    return take


original = capture()
raw = original.read_bytes()
checkpoint = declared_bytes(original)
frames = (len(raw) - 104) // 8
assert frames > checkpoint // 8
tail = array("f")
tail.frombytes(raw[104+checkpoint:104+frames*8])
tail_rms = math.sqrt(sum(value * value for value in tail) / len(tail))
assert tail_rms > .01 and all(math.isfinite(value) for value in tail)
result = {"status": "PASS", "checkpointFrames": checkpoint // 8, "wholeFramesOnDisk": frames,
          "extraFrames": frames - checkpoint // 8, "tailRms": tail_rms,
          "originalSha256": hashlib.sha256(raw).hexdigest(), "captureOnly": args.capture_only}
if not args.capture_only:
    def recover_case(name, source, outcome, panel_title):
        report = out / (name + ".json")
        before = hashlib.sha256(source.read_bytes()).hexdigest()
        proc = subprocess.run([str(exe), "--recording-recover-test", str(source), str(report)],
                              creationflags=flags, timeout=30,
                              env={**os.environ, "SYZYGY_NATIVE_PREVIEW_HOME": str(out / "recovery-profile")})
        details = read_report(report)
        assert proc.returncode == (1 if outcome == "RECOVERY_FAILED" else 0), details
        assert details["result"]["status"] == outcome and details["panelTitle"] == panel_title, details
        assert details["revealEnabled"] and not details["audioDeviceOpened"]
        if panel_title == "Recovered partial WAV":
            missing = details["result"]["missingDeclaredFrames"]
            wording = "frame is" if missing == 1 else "frames are"
            assert f"{missing} {wording} missing from the declared WAV length." in details["panelDetail"]
        assert hashlib.sha256(source.read_bytes()).hexdigest() == before
        return details["result"]

    def verify_copy(repaired, expected_bytes, trimmed=0):
        destination = Path(repaired["file"])
        assert destination.parent == original.parent and destination != original
        assert repaired["discardedBytes"] == trimmed and repaired["frames"] * 8 == len(expected_bytes)
        recovered = destination.read_bytes()
        assert declared_bytes(destination) == len(expected_bytes)
        assert struct.unpack_from("<I", recovered, 4)[0] == len(recovered) - 8
        assert recovered[104:] == expected_bytes
        return destination

    crash = recover_case("crash-recovery", original, "RECOVERED", "Recovered copy")
    assert crash["checkpointFrames"] == checkpoint // 8 and crash["missingDeclaredFrames"] == 0
    first_copy = verify_copy(crash, raw[104:104+frames*8], len(raw) - 104 - frames*8)
    first_bytes = first_copy.read_bytes()
    duplicate = recover_case("recovery-repeat", original, "RECOVERED", "Recovered copy")
    second_copy = verify_copy(duplicate, raw[104:104+frames*8], len(raw) - 104 - frames*8)
    assert first_copy != second_copy and first_copy.read_bytes() == first_bytes
    assert recover_case("valid-wav", first_copy, "UNCHANGED", "WAV header is current")["frames"] == frames

    torn_riff = out / "torn-riff-sizes.wav"
    mixed_riff = bytearray(first_bytes)
    # The outer length made it to disk, while the data length is stale.
    struct.pack_into("<I", mixed_riff, 100, checkpoint)
    torn_riff.write_bytes(mixed_riff)
    repaired = recover_case("torn-riff-sizes", torn_riff, "RECOVERED", "Recovered copy")
    assert repaired["checkpointFrames"] is None and repaired["missingDeclaredFrames"] is None
    verify_copy(repaired, first_bytes[104:])

    partial = out / "partial-frame.wav"
    partial.write_bytes(raw[:104+frames*8] + b"abc")
    verify_copy(recover_case("partial-frame", partial, "RECOVERED", "Recovered copy"), raw[104:104+frames*8], 3)
    truncated = out / "truncated-data.wav"
    truncated.write_bytes(raw[:104+checkpoint-16])
    truncated_recovery = recover_case("truncated-data", truncated, "RECOVERED", "Recovered partial WAV")
    assert truncated_recovery["missingDeclaredFrames"] == 2
    verify_copy(truncated_recovery, raw[104:104+checkpoint-16])

    # Exercise RF64 header validation without allocating a multi-GiB fixture.
    rf64 = out / "rf64-checkpoint.wav"
    fmt = struct.pack("<4sIHHIIHHHHI", b"fmt ", 40, 0xfffe, 2, 48000, 384000, 8, 32, 22, 32, 0)
    guid = bytes.fromhex("0300000000001000800000aa00389b71")
    riff = struct.pack("<4sI4s4sIQQ12x", b"RF64", 0xffffffff, b"WAVE", b"ds64", 28, checkpoint+96, checkpoint)
    rf64.write_bytes(riff + fmt + guid + struct.pack("<4sI", b"data", 0xffffffff) + raw[104:104+frames*8])
    verify_copy(recover_case("rf64-checkpoint", rf64, "RECOVERED", "Recovered copy"), raw[104:104+frames*8])
    truncated_rf64 = out / "truncated-rf64.wav"
    truncated_rf64.write_bytes(rf64.read_bytes()[:104+checkpoint-8])
    rf64_recovery = recover_case("truncated-rf64", truncated_rf64, "RECOVERED", "Recovered partial WAV")
    assert rf64_recovery["missingDeclaredFrames"] == 1
    verify_copy(rf64_recovery, raw[104:104+checkpoint-8])
    torn_rf64 = out / "torn-rf64-sizes.wav"
    mixed_rf64 = bytearray(rf64.read_bytes())
    struct.pack_into("<Q", mixed_rf64, 20, len(mixed_rf64) - 8)
    torn_rf64.write_bytes(mixed_rf64)
    repaired = recover_case("torn-rf64-sizes", torn_rf64, "RECOVERED", "Recovered copy")
    assert repaired["checkpointFrames"] is None
    verify_copy(repaired, first_bytes[104:])
    bad = out / "wrong-format.wav"
    bad.write_bytes(b"bad!" + raw[4:])
    recover_case("wrong-format", bad, "RECOVERY_FAILED", "Could not recover WAV")
    wrong_depth = out / "wrong-sample-width.wav"
    wrong_depth_bytes = bytearray(mixed_riff)
    struct.pack_into("<H", wrong_depth_bytes, 94, 16)
    wrong_depth.write_bytes(wrong_depth_bytes)
    recover_case("wrong-sample-width", wrong_depth, "RECOVERY_FAILED", "Could not recover WAV")
    nonfinite = out / "nonfinite.wav"
    nonfinite.write_bytes(raw[:104+checkpoint] + struct.pack("<ff", math.inf, 0))
    recover_case("nonfinite-samples", nonfinite, "RECOVERY_FAILED", "Could not recover WAV")
    assert not list(out.glob("wrong-format-recovered*.wav")) and not list(out.glob("nonfinite-recovered*.wav"))
    assert not list(out.glob("wrong-sample-width-recovered*.wav"))
    if os.name == "nt":
        with original.open("r+b"):
            open_result = recover_case("active-writer", original, "RECOVERY_FAILED", "Could not recover WAV")
        assert "Stop any recording" in open_result["error"]
    result.update(cases=12+(os.name=="nt"), recoveredFile=str(first_copy), originalPreserved=True, samplesExact=True,
                  repeatedRecoveryDidNotOverwrite=True, audioDeviceOpened=False)
(out / "result.json").write_text(json.dumps(result, indent=2))
print(json.dumps(result, indent=2))
