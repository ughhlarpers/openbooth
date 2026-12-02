"""Run a software-only shared-playback probe from either end of an Internet room."""
import argparse
import array
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import secrets
import struct
import subprocess
import sys
import time
import wave


PUBLIC_SERVICE = "https://rooms.alexspi.nz"


def read(path):
    return json.loads(path.read_text(encoding="utf-8"))


def write(path, value):
    temp = path.with_suffix(".tmp")
    temp.write_text(json.dumps(value, indent=2), encoding="utf-8")
    deadline = time.monotonic() + 2
    while True:
        try:
            temp.replace(path)
            return
        except PermissionError:
            if time.monotonic() >= deadline:
                raise
            time.sleep(0.025)


def wait(check, label, seconds, process=None):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        if process is not None and process.poll() is not None:
            raise RuntimeError(f"{label}: application exited {process.returncode}")
        try:
            result = check()
            if result:
                return result
        except (FileNotFoundError, PermissionError, json.JSONDecodeError):
            pass
        time.sleep(0.05)
    raise TimeoutError(label)


def fixture(path):
    samples = array.array("h")
    for i in range(24000 * 16):
        t = i / 24000
        kick = 0.6 * math.exp(-(t % 0.5) * 35) * math.sin(2 * math.pi * 100 * t)
        samples.extend(int(24000 * (kick + 0.06 * math.sin(2 * math.pi * hz * t)))
                       for hz in (440, 660))
    if sys.byteorder != "little":
        samples.byteswap()
    with wave.open(str(path), "wb") as output:
        output.setparams((2, 2, 24000, 0, "NONE", ""))
        output.writeframes(samples.tobytes())
    return {"identity": hashlib.sha256(path.read_bytes()).hexdigest(), "bytes": path.stat().st_size}


def wav_evidence(path, report):
    with path.open("rb") as wav:
        header = wav.read(12)
        assert header[:4] == b"RIFF" and header[8:] == b"WAVE"
        while chunk := wav.read(8):
            kind, size = struct.unpack("<4sI", chunk)
            if kind == b"fmt ":
                tag, channels, rate, _, align, bits = struct.unpack("<HHIIHH", wav.read(16))
                assert (tag, channels, align, bits) == (3, 2, 8, 32)
                wav.seek(size - 16 + (size & 1), 1)
            elif kind == b"data":
                samples = array.array("f")
                samples.fromfile(wav, size // 4)
                break
            else:
                wav.seek(size + (size & 1), 1)
    if sys.byteorder != "little":
        samples.byteswap()
    frames = len(samples) // 2
    rms = math.sqrt(sum(value * value for value in samples) / len(samples))
    assert math.isfinite(rms) and rms > 0.0001
    assert report["status"] == "PASS" and report["droppedFrames"] == 0
    assert report["acceptedFrames"] == report["writtenFrames"] == frames
    return {"frames": frames, "rate": rate, "rms": rms, "droppedFrames": 0}


def app_probe(args):
    out = args.out
    out.mkdir(parents=True, exist_ok=False)
    host = args.role == "host"
    direct = args.path == "direct"
    source = out / "synthetic-track.wav"
    track = fixture(source) if host else read(args.rendezvous)["track"]
    config = {
        "service": args.service, "mode": "host" if host else "join",
        "peer": secrets.token_hex(4), "name": f"Syzygy CI {args.role}",
        "durationMs": 60000, "sharedTracks": True, "sourceSoftware": True,
        "sourcePublicRoom": args.service == PUBLIC_SERVICE, "sourceDirect": direct,
    }
    if not host:
        config["code"] = read(args.rendezvous)["room"]
    write(out / "config.json", config)
    state_path = out / "capture.json"
    commands = []
    stage = "launch"
    process = None

    def issue(**command):
        commands.append({"id": len(commands) + 1, "command": command})
        write(out / "capture.commands.json", commands)

    def observe(label, predicate, seconds=15):
        nonlocal stage
        stage = label
        def check():
            state = read(state_path)
            return state if predicate(state) else None
        return wait(check, label, seconds, process)

    try:
        process = subprocess.Popen(
            [str(args.exe), "--shared-mixer-probe", str(out / "config.json"), str(state_path)],
            env={**os.environ, "SYZYGY_NATIVE_PREVIEW_HOME": str(out / "profile")},
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
            creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0,
        )
        joined = observe("join", lambda s: s.get("recording") and s["session"]["phase"] == "joined")
        if host:
            write(args.rendezvous, {"room": joined["session"]["room"], "track": track})
        observe("peer clock", lambda s: s["session"]["clockSynced"] and
                s["session"]["compatiblePeers"] == 1, 30)
        observe("required carrier", lambda s: s["session"]["transportPath"] == args.path, 15)
        load_started = time.monotonic()
        if host:
            issue(t="load", deck=0, source=str(source))
        prepared = observe("shared track", lambda s: s["decks"][0]["ready"] and
                           s["decks"][0]["identity"] == track["identity"], 20)
        load_to_ready_ms = (time.monotonic() - load_started) * 1000
        deck = prepared["decks"][0]
        assert deck["sharedAnalysis"] is (not host)
        assert deck["analysisWorker"] is host and deck["gridBpm"] > 0 and deck["waveBytes"] > 0
        if not host:
            issue(t="monitor", field="cue", deck=0, on=True)
            observe("guest CUE", lambda s: s["privateCue"][0])
            issue(t="play", deck=0)
        observe("guest PLAY", lambda s: s["decks"][0]["nativePlaying"] and
                s["privateCue"][0] is (not host))
        samples = []
        for _ in range(24):
            row = observe("steady playback", lambda s: s["decks"][0]["position"] > 0.25)
            position, session = row["decks"][0], row["session"]
            assert session["transportPath"] == args.path and position["nativePlaying"]
            raw_session = session["sessionNow"] + (position["rawHostNs"] - row["nativeNowNs"]) / 1e6
            samples.append({
                "sessionMs": raw_session, "nativePosition": position["rawPosition"],
                "rate": position["rate"], "rttMs": session["rttMs"], "jitterMs": session["jitterMs"],
            })
            time.sleep(0.1)
        issue(t="transport-evidence")
        route = observe("bulk carrier counters", lambda s: isinstance(s.get("transportEvidence"), dict))
        transport = route["transportEvidence"]
        actual = transport["bulk"]
        carrier_issues = []
        if transport["path"] != args.path:
            carrier_issues.append("unexpected transport path after playback")
        required_key, other_key = ("directBytes", "relayBytes") if direct else ("relayBytes", "directBytes")
        if actual[other_key] != 0:
            carrier_issues.append("bulk bytes used the other carrier")
        if host and actual[required_key] < track["bytes"]:
            carrier_issues.append("required carrier did not account for the full audio payload")
        if direct:
            links = transport["links"]
            if len(links) != 1 or links[0]["path"] != "direct":
                carrier_issues.append("expected one direct peer")
            elif "relay" in (links[0].get("localType"), links[0].get("remoteType")):
                carrier_issues.append("selected relay candidate")
        stage = "final programme"
        assert process.wait(timeout=65) == 0
        final = read(state_path)
        assert final["status"] == "CAPTURED" and final["sourceSoftware"]
        assert not final["audioDeviceOpened"] and not final["engineSimulation"] and not final["errors"]
        assert final["nativeServoDropped"] == 0
        result = {
            "status": "PASS", "role": args.role, "os": platform.system(),
            "architecture": platform.machine(), "exeSha256": hashlib.sha256(args.exe.read_bytes()).hexdigest(),
            "path": args.path, "transport": transport, "carrierIssues": carrier_issues,
            "track": track, "loadToReadyMs": load_to_ready_ms,
            "analysisHash": deck["analysisHash"], "gridBpm": deck["gridBpm"],
            "gridOrigin": deck["gridOrigin"], "privateCue": not host,
            "servoSnaps": sum(servo["snaps"] for servo in final["servo"]),
            "programme": wav_evidence(out / "capture.wav", final["recordingReport"]),
            "samples": samples,
        }
        write(out / "result.json", result)
    except Exception as error:
        # Keep reusable evidence free of room codes and internal profiles.
        try:
            observed = read(state_path)["session"]["transportPath"]
        except (OSError, KeyError, json.JSONDecodeError):
            observed = "unavailable"
        write(out / "result.json", {"status": "FAIL", "stage": stage, "errorType": type(error).__name__,
                                    "expectedPath": args.path, "observedPath": observed})
        raise
    finally:
        if process is not None and process.poll() is None:
            process.kill()
            process.wait(timeout=5)


def compare(host_path, guest_path, out):
    host, guest = read(host_path), read(guest_path)
    for key in ("track", "analysisHash", "gridBpm", "gridOrigin", "path"):
        assert host[key] == guest[key], key
    differences = []
    for h in host["samples"]:
        g = min(guest["samples"], key=lambda row: abs(row["sessionMs"] - h["sessionMs"]))
        separation = h["sessionMs"] - g["sessionMs"]
        if abs(separation) <= 150:
            guest_at_host = g["nativePosition"] + separation * g["rate"] / 1000
            differences.append(abs(h["nativePosition"] - guest_at_host) * 1000)
    assert len(differences) >= 5, "Insufficient overlapping native playhead samples"
    carrier_issues = {role: report.get("carrierIssues", []) for role, report in (("host", host), ("guest", guest))}
    alignment_passed = max(differences) <= 50
    carrier_passed = not any(carrier_issues.values())
    result = {
        "status": "PASS" if alignment_passed and carrier_passed else "FAIL",
        "alignmentPassed": alignment_passed, "carrierPassed": carrier_passed,
        "carrierIssues": carrier_issues,
        "matchedSamples": len(differences), "maxNativeDifferenceMs": max(differences),
        "differencesMs": differences,
    }
    write(out, result)
    assert result["status"] == "PASS", result


def main():
    parser = argparse.ArgumentParser()
    modes = parser.add_subparsers(dest="role", required=True)
    for role in ("host", "guest"):
        mode = modes.add_parser(role)
        for arg in ("exe", "out", "rendezvous"):
            mode.add_argument(f"--{arg}", type=lambda value: Path(value).resolve(), required=True)
        mode.add_argument("--service", dest="service", default=PUBLIC_SERVICE)
        mode.add_argument("--path", choices=("direct", "relay"), default="relay")
    summary = modes.add_parser("compare")
    for arg in ("host", "guest", "out"):
        summary.add_argument(f"--{arg}", type=Path, required=True)
    args = parser.parse_args()
    if args.role == "compare":
        compare(args.host, args.guest, args.out)
    else:
        app_probe(args)


if __name__ == "__main__":
    main()
