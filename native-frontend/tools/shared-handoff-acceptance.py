"""Two software-only native booths using the real handoff panel and audio scheduler."""
import argparse
import array
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import time
import wave


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--exe", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    args = p.parse_args()
    exe, out = args.exe.resolve(strict=True), args.out.resolve()
    windows = os.name == "nt"
    flags = subprocess.CREATE_NO_WINDOW if windows else 0
    if (exe.parent / ("syzygy-engine-x64.exe" if windows else "syzygy-engine")).exists():
        p.error("use a source-only build")
    out.mkdir(parents=True, exist_ok=False)
    clients, commands, evidence, clips = {}, {}, {}, {}
    fixtures = {}
    for name, hz in [("a", 220), ("b", 660)]:
        path = out / f"handoff-{name}.wav"
        samples = array.array("h")
        for n in range(24000):
            signal = int(6000 * math.sin(math.tau * hz * n / 24000))
            samples.extend((signal, signal // 2))
        with wave.open(str(path), "wb") as stream:
            stream.setparams((2, 2, 24000, 0, "NONE", "not compressed"))
            stream.writeframes(samples.tobytes() * 30)
        fixtures[name] = (path, hashlib.sha256(path.read_bytes()).hexdigest())

    def report(name):
        deadline = time.monotonic() + 2
        while True:
            try:
                return json.loads((out / f"{name}.json").read_text(encoding="utf-8"))
            except (OSError, ValueError):
                if time.monotonic() >= deadline:
                    raise
                time.sleep(.01)

    def wait(predicate, label, seconds=12):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            try:
                result = predicate()
                if result:
                    return result
            except (OSError, ValueError, KeyError):
                pass
            time.sleep(.025)
        raise AssertionError("Timed out: " + label)

    def command(name, command_type, **fields):
        pending = commands[name]
        pending.append({"id": len(pending) + 1, "command": {"t": command_type, **fields}})
        dest = out / f"{name}.commands.json"
        tmp = dest.with_suffix(".tmp")
        tmp.write_text(json.dumps(pending), encoding="utf-8")
        wait(lambda: replace_command(tmp, dest), "command file")
        wait(lambda: report(name)["commandId"] == len(pending), name + " command")

    def ui(name, action, **fields):
        command(name, "handoff-ui", action=action, **fields)

    def panel(name):
        return report(name)["handoff"]

    def take(label):
        evidence[label] = {name: report(name) for name in clients}
        print("PASS", label, flush=True)

    def playing(deck, value, names=("a", "b")):
        return all(report(n)["decks"][deck]["nativePlaying"] == value for n in names)

    def record_window(name, label):
        start = report(name)["recordingReport"]["acceptedFrames"]
        time.sleep(.25)
        clips[label] = name, start, report(name)["recordingReport"]["acceptedFrames"]

    def played(name):
        outcome = panel(name).get("outcome") or {}
        return outcome if outcome["state"] == "played" else None

    def assert_boundary(outcome):
        delta = outcome["appliedFrame"] - outcome["requestedFrame"]
        assert 0 <= delta < 128, outcome
        assert abs(outcome["nativeBoundaryErrorMs"]) < 25, outcome

    root = Path(__file__).resolve().parents[2]
    with (out / "service.log").open("w", encoding="utf-8") as log:
        service = subprocess.Popen([str(exe.parent / ("node.exe" if windows else "node")),
            str(root / "native-frontend/tools/room-test-service.mjs")],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log, creationflags=flags)
        try:
            url = json.loads(service.stdout.readline())["url"]
            for name in ("a", "b"):
                config = out / f"{name}.config.json"
                code = report("a")["session"]["room"] if name == "b" else None
                config.write_text(json.dumps({"service": url, "mode": "join" if name == "b" else "host",
                    "code": code, "peer": name * 4, "name": name, "durationMs": 45000,
                    "sharedTracks": True, "sourceSoftware": True, "sourceDirect": True}), encoding="utf-8")
                commands[name] = []
                clients[name] = subprocess.Popen([str(exe), "--shared-mixer-probe", str(config),
                    str(out / f"{name}.json")], env={**os.environ, "SYZYGY_NATIVE_PREVIEW_HOME": str(out / f"{name}-profile")},
                    creationflags=flags)
                wait(lambda: report(name)["recording"] and report(name)["session"]["phase"] == "joined", name + " launch")
            wait(lambda: all(report(name)["session"]["compatiblePeers"] == 1 and
                 report(name)["session"]["transportPath"] == "direct" and
                 report(name)["session"]["clockSettled"] for name in clients), "two direct peers with settled clocks")
            for deck, name in enumerate(("a", "b")):
                prepared = {"prepared": True, "bpm": 120, "firstBeatSec": 0, "key": "8A",
                            "title": "Handoff fixture " + name, "variable": False, "beats": [],
                            "threeBand": "Hjxa" * 3000, "rgb": "", "hotCues": []}
                command(name, "load", deck=deck, source=str(fixtures[name][0]), preparation=prepared)
            wait(lambda: all(all(d["ready"] for d in report(n)["decks"][:2]) for n in clients), "both decks ready")
            for name in clients:
                ui(name, "show")
            for name, deck, sections in [("a", 1, [(1, 0, 10), (4, 10, 30)]),
                                         ("b", 2, [(1, 0, 6), (3, 6, 14), (4, 14, 22), (5, 22, 30)])]:
                for kind, start, end in sections:
                    ui(name, "mark", deck=deck, kind=kind, start=str(start), end=str(end))
                    assert panel(name)["status"] == "Section saved", panel(name)
            wait(lambda: panel("b")["incomingDeck"] == 2 and panel("b")["entryItems"] == 4, "guest's entry choices")
            ui("b", "entry", id=1)
            ui("b", "prepare")
            assert playing(1, False) and panel("b")["status"].startswith("Entry cue prepared")
            ui("b", "ready")
            wait(lambda: "ready" in panel("a")["incoming"].lower(), "remote ready flag")
            command("b", "monitor", field="cue", deck=1, on=True)
            command("b", "ui-control", path="ch1.fader", value=0.)
            command("a", "play", deck=0)
            wait(lambda: playing(0, True) and panel("b")["armEnabled"], "confirmed outgoing boundary")
            assert "bars to go" in panel("b")["reference"]
            take("prepared_paused_and_ready")
            ui("b", "arm")
            assert panel("b")["armed"]
            ui("b", "cancel")
            assert not panel("b")["armed"] and playing(1, False)
            take("explicit_cancel")
            ui("b", "arm")
            command("a", "rate", deck=0, value=1.05)
            wait(lambda: not panel("b")["armed"], "tempo change disarms")
            assert playing(1, False)
            command("a", "rate", deck=0, value=1)
            wait(lambda: panel("b")["armEnabled"], "re-arm after tempo change")
            ui("b", "arm")
            command("a", "seek", deck=0, position=1.)
            wait(lambda: not panel("b")["armed"], "outgoing seek disarms")
            wait(lambda: panel("b")["armEnabled"], "re-arm after seeking")
            ui("b", "arm")
            loop = {"active": True, "hasLoop": True, "start": 0., "end": 2., "beats": 4., "pending": None}
            command("a", "loop-edit", deck=0, state=loop)
            wait(lambda: not panel("b")["armed"] and not panel("b")["armEnabled"], "active loop requires manual handoff")
            assert playing(1, False)
            take("tempo_seek_and_loop_invalidate_arm")
            command("a", "loop-edit", deck=0, state={**loop, "active": False})
            wait(lambda: panel("b")["armEnabled"], "re-arm after leaving loop")
            ui("b", "arm")
            first = wait(lambda: played("b"), "first audio-clock handoff", 15)
            assert_boundary(first)
            wait(lambda: playing(1, True), "both booths follow the first start")
            record_window("b", "private_cue_with_closed_fader")
            take("first_handoff")
            command("b", "ui-control", path="ch1.fader", value=.7)
            command("a", "play", deck=0)
            wait(lambda: playing(0, False), "first deck paused")
            for name in clients:
                ui(name, "select", out=2, **{"in":1})
            wait(lambda: panel("a")["incomingDeck"] == 1 and panel("a")["entryItems"] == 2, "host's entry choices")
            ui("a", "entry", id=1)
            wait(lambda: panel("a")["entry"] == 1, "host's selected entry cue")
            ui("a", "ready")
            wait(lambda: panel("a")["ready"], "host is ready")
            wait(lambda: panel("a")["armEnabled"], "second owner ready")
            ui("a", "arm")
            second = wait(lambda: played("a"), "second audio-clock handoff", 12)
            assert_boundary(second)
            wait(lambda: playing(0, True), "both booths follow the second start")
            take("second_handoff")
            command("b", "disconnect")
            wait(lambda: report("a")["session"]["peers"] == 0 and playing(0, True, ("a",)), "non-disruptive peer removal")
            record_window("a", "after_peer_disconnect")
            take("peer_disconnect")
            wavs = {}
            for name, client in clients.items():
                assert client.wait(timeout=52) == 0
                final = report(name)
                recording = final["recordingReport"]
                assert final["sourceSoftware"] and not final["audioDeviceOpened"] and not final["errors"]
                assert recording["status"] == "PASS" and recording["droppedFrames"] == 0
                assert final["nativeServoDropped"] == 0
                wavs[name] = read_float_wav(out / f"{name}.wav")
                assert len(wavs[name])//2 == recording["writtenFrames"] == recording["acceptedFrames"]
            cue_name, begin, end = clips["private_cue_with_closed_fader"]
            values = wavs[cue_name][2*begin:2*end:2]
            programme_amp, cue_amp = tone(values, 220), tone(values, 660)
            assert programme_amp > .01 and cue_amp < programme_amp * .01,(programme_amp, cue_amp)
            recording_name, begin, end = clips["after_peer_disconnect"]
            assert max(map(abs, wavs[recording_name][2*begin:2*end])) > .01
            for name, (file, digest) in fixtures.items():
                assert hashlib.sha256(file.read_bytes()).hexdigest() == digest
                assert list((out / f"{name}-profile/SyzygyNativePreview/handoff-v1").glob(digest + ".json"))
            result = {"status": "PASS", "first": first, "second": second, "checks": list(evidence),
                      "programmePeakAt220Hz": programme_amp, "privateCueLeakAt660Hz": cue_amp,
                      "recordingFrames": {name: len(samples)//2 for name, samples in wavs.items()},
                      "scope": "Windows software output, two clients with isolated local room service"}
        except Exception as error:
            result = {"status": "FAIL", "error": str(error), "checks": list(evidence)}
            raise
        finally:
            (out / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
            (out / "events.json").write_text(json.dumps(evidence, indent=2), encoding="utf-8")
            for client in clients.values():
                if client.poll() is None:
                    client.kill()
                    client.wait(timeout=5)
            service.stdin.close()
            try:
                service.wait(timeout=5)
            except subprocess.TimeoutExpired:
                service.kill()
                service.wait(timeout=5)


def replace_command(source, target):
    try:
        os.replace(source, target)
        return True
    except PermissionError:
        return False


def read_float_wav(path):
    raw = path.read_bytes()
    assert raw[:4] == b"RIFF"
    at = 12
    while at+8 <= len(raw):
        key, size = struct.unpack_from("<4sI", raw, at)
        at += 8
        if key == b"data":
            samples = array.array("f")
            samples.frombytes(raw[at:at+size])
            assert samples and all(math.isfinite(v) for v in samples)
            return samples
        at += size + (size & 1)
    raise AssertionError("Missing WAV data")


def tone(values, hz):
    assert len(values) >= 7200
    window = values[:7200]
    phase = math.tau * hz / 48000
    return 2 * math.hypot(sum(v*math.cos(i*phase) for i,v in enumerate(window)),
                          sum(v*math.sin(i*phase) for i,v in enumerate(window))) / len(window)


if __name__ == "__main__":
    main()
