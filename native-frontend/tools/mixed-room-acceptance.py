"""Run a software-only shared-playback probe from either end of an Internet room."""
import argparse
import array
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import re
import secrets
import struct
import subprocess
import sys
import tempfile
import time
import urllib.request
import wave


PUBLIC_SERVICE = "https://rooms.alexspi.nz"
PROGRAMME_RMS_FLOOR = .0001


def room_code(value):
    code = value.strip().upper()
    if not re.fullmatch(r"[A-Z2-9]{10}", code):
        raise argparse.ArgumentTypeError("Enter the ten-character test room code")
    return code


def executable_digest(value):
    if not re.fullmatch(r"[0-9a-fA-F]{64}", value):
        raise argparse.ArgumentTypeError("Enter a 64-character hexadecimal SHA-256 digest")
    return value.lower()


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


def fixture(path, seconds=16):
    samples = array.array("h")
    for i in range(24000 * seconds):
        t = i / 24000
        kick = 0.6 * math.exp(-(t % 0.5) * 35) * math.sin(2 * math.pi * 100 * t)
        samples.extend(int(24000 * (kick + 0.06 * math.sin(2 * math.pi * hz * t)))
                       for hz in (440, 660))
    # Give each rehearsal its own audio identity without adding a separate ID
    # to the room protocol or exposing the room code in the result.
    for index, byte in enumerate(secrets.token_bytes(16)):
        for bit in range(8):
            at = index * 8 + bit
            samples[at] = (samples[at] & ~1) | ((byte >> bit) & 1)
    if sys.byteorder != "little":
        samples.byteswap()
    with wave.open(str(path), "wb") as output:
        output.setparams((2, 2, 24000, 0, "NONE", ""))
        output.writeframes(samples.tobytes())
    return {"identity": hashlib.sha256(path.read_bytes()).hexdigest(), "bytes": path.stat().st_size}


def wav_evidence(path, report, continuous_span=None, reconnect_span=None):
    length = path.stat().st_size
    rate = None
    samples = None
    with path.open("rb") as wav:
        header = wav.read(12)
        assert len(header) == 12 and header[:4] == b"RIFF" and header[8:] == b"WAVE"
        assert struct.unpack_from("<I", header, 4)[0] == length - 8, "WAV was not finalized"
        while wav.tell() < length:
            chunk = wav.read(8)
            assert len(chunk) == 8, "Incomplete WAV chunk header"
            kind, size = struct.unpack("<4sI", chunk)
            end = wav.tell() + size + (size & 1)
            assert end <= length, "WAV chunk extends past the file"
            if kind == b"fmt ":
                assert rate is None and size >= 16, "Invalid WAV format chunk"
                tag, channels, rate, _, align, bits = struct.unpack("<HHIIHH", wav.read(16))
                assert (tag, channels, align, bits) == (3, 2, 8, 32) and rate >= 100
            elif kind == b"data":
                assert samples is None and size > 0 and size % 8 == 0, "Incomplete stereo PCM frames"
                samples = array.array("f")
                samples.fromfile(wav, size // 4)
            wav.seek(end)
    assert rate is not None and samples is not None, "WAV is missing format or PCM data"
    if sys.byteorder != "little":
        samples.byteswap()
    frames = len(samples) // 2
    rms = math.sqrt(sum(value * value for value in samples) / len(samples))
    assert math.isfinite(rms) and rms > PROGRAMME_RMS_FLOOR
    assert report["status"] == "PASS" and report["droppedFrames"] == report["rejectedFrames"] == 0
    assert report["takeIncomplete"] is False and report["lossCountKnown"] is True
    assert report["acceptedFrames"] == report["writtenFrames"] == frames
    results = {"frames": frames, "rate": rate, "rms": rms, "droppedFrames": 0, "rejectedFrames": 0}
    for key, span in (("continuousSpan", continuous_span), ("reconnectSpan", reconnect_span)):
        if span is None:
            continue
        start, end = span
        window = rate // 100
        assert 0 <= start < end <= frames and end - start >= window, key
        offsets = list(range(start, end - window + 1, window))
        if offsets[-1] != end - window:
            offsets.append(end - window)  # Include the trailing frames at full window length.
        channel_rms = [
            min(math.sqrt(math.fsum(v * v for v in samples[2 * at + channel:2 * (at + window):2])
                          / window) for at in offsets)
            for channel in range(2)
        ]
        assert min(channel_rms) > PROGRAMME_RMS_FLOOR, f"Low-energy 10 ms programme window in {key}: {channel_rms}"
        results[key] = {"frames": end - start, "windowFrames": window, "windows": len(offsets),
                        "minimumChannelRms": channel_rms}
    return results


def app_probe(args):
    out = args.out
    out.mkdir(parents=True, exist_ok=False)
    host = args.role == "host"
    direct = args.path != "relay"
    source = out / "synthetic-track.wav"
    code_only = args.rendezvous is None
    rendezvous = read(args.rendezvous) if not host and not code_only else {}
    seconds = 48 if args.succession else 24 if args.recover else 16
    track = fixture(source, seconds) if host else rendezvous.get("track")
    guest_peer = rendezvous.get("guestPeer") if not host and not code_only else secrets.token_hex(4)
    config = {
        "service": args.service, "mode": "host" if host else "join",
        "peer": secrets.token_hex(4) if host else guest_peer, "name": f"OpenBooth CI {args.role}",
        "durationMs": 60000, "sharedTracks": True, "sourceSoftware": True,
        "sourcePublicRoom": args.service == PUBLIC_SERVICE, "sourceDirect": direct,
    }
    if not host:
        config["code"] = args.room_code if code_only else rendezvous["room"]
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

    def playback_samples(label, require_initial_carrier=True):
        samples = []
        for _ in range(24):
            row = observe(label, lambda s: s["decks"][0]["position"] > 0.25)
            position, session = row["decks"][0], row["session"]
            carrier = session["transportPath"]
            assert carrier in ("direct", "relay") and position["nativePlaying"]
            if require_initial_carrier and args.path != "auto":
                assert carrier == args.path
            assert row["privateCue"][0] is (not host)
            raw_session = session["sessionNow"] + (position["rawHostNs"] - row["nativeNowNs"]) / 1e6
            samples.append({
                "sessionMs": raw_session, "nativePosition": position["rawPosition"],
                "rate": position["rate"], "rttMs": session["rttMs"], "jitterMs": session["jitterMs"],
                "recordingFrame": row["recordingReport"]["acceptedFrames"],
                "carrier": carrier,
            })
            time.sleep(0.1)
        return samples

    def has_fader(state, value, peer):
        return any(control["path"] == "ch3.fader" and control["peer"] == peer and
                   math.isclose(control["value"], value, abs_tol=0.0001)
                   for control in state["session"]["controls"])

    def recover_room(host_peer):
        # Use real shared controls on the empty fourth deck to order the two
        # probes without introducing a separate synchronization channel.
        if host:
            issue(t="ui-control", path="ch3.fader", value=0.37)
            observe("guest fader after reconnect", lambda s: has_fader(s, 0.62, guest_peer))
            issue(t="handoff", peer=guest_peer)
            reconnect_ms = None
        else:
            observe("host ready for guest reconnect", lambda s: has_fader(s, 0.37, host_peer))
            started = time.monotonic()
            issue(t="reconnect")
            observe("guest reconnect started", lambda s: s["session"]["phase"] == "reconnecting")
            observe("guest restored room playback", lambda s: s["session"]["phase"] == "joined" and
                    s["session"]["compatiblePeers"] == 1 and s["session"]["clockSynced"] and
                    s["decks"][0]["nativePlaying"])
            reconnect_ms = (time.monotonic() - started) * 1000
            issue(t="ui-control", path="ch3.fader", value=0.62)

        recovered = observe("guest authority with playback", lambda s: s["session"]["authority"] == guest_peer and
                            s["session"]["clockSynced"] and s["decks"][0]["nativePlaying"])
        assert recovered["decks"][0]["identity"] == track["identity"]
        assert recovered["privateCue"][0] is (not host)
        if host:
            # Signal only once the new follower has synchronized its clock.
            issue(t="ui-control", path="ch3.fader", value=0.83)
            observe("new authority received shared fader", lambda s: has_fader(s, 0.91, guest_peer))
        else:
            observe("former authority synchronized", lambda s: has_fader(s, 0.83, host_peer))
            issue(t="ui-control", path="ch3.fader", value=0.91)
        return {"reconnectMs": reconnect_ms, "guestIsAuthority": True, "sharedFader": 0.91,
                "samples": playback_samples("playback after authority handoff", require_initial_carrier=False)}

    def test_automatic_succession(host_peer):
        if not host:
            observe("remaining DJ ready for authority departure", lambda s: has_fader(s, 0.77, host_peer))
            issue(t="disconnect")
            observe("current authority disconnected", lambda s: s["session"]["phase"] == "offline")
            return {"authorityDisconnected": True}, None

        before = observe("programme before losing authority", lambda s: s["recording"] and
                         s["session"]["authority"] == guest_peer and s["decks"][0]["nativePlaying"])
        issue(t="ui-control", path="ch3.fader", value=0.77)
        started = time.monotonic()
        promoted = observe("remaining DJ automatically became authority",
                           lambda s: s["session"]["authority"] == host_peer and s["session"]["peers"] == 0
                           and s["session"]["clockSynced"] and s["decks"][0]["nativePlaying"], 30)
        promotion_ms = (time.monotonic() - started) * 1000
        assert promoted["decks"][0]["identity"] == track["identity"] and not promoted["privateCue"][0]
        issue(t="ui-control", path="ch3.fader", value=0.56)
        after = observe("new authority playback and mixer still respond", lambda s:
                        s["decks"][0]["nativePlaying"] and s["decks"][0]["position"] >= promoted["decks"][0]["position"] + 1
                        and has_fader(s, 0.56, host_peer))
        span = (before["recordingReport"]["acceptedFrames"], after["recordingReport"]["acceptedFrames"])
        return {"automaticPromotionMs": promotion_ms, "isolatedAuthority": True}, span

    try:
        process = subprocess.Popen(
            [str(args.exe), "--shared-mixer-probe", str(out / "config.json"), str(state_path)],
            env={**os.environ, "SYZYGY_NATIVE_PREVIEW_HOME": str(out / "profile")},
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
            creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0,
        )
        joined = observe("join", lambda s: s.get("recording") and s["session"]["phase"] == "joined")
        if host:
            if code_only:
                print(f"Room code: {joined['session']['room']}", flush=True)
            else:
                write(args.rendezvous, {"room": joined["session"]["room"], "track": track, "guestPeer": guest_peer})
        host_peer = joined["session"]["authority"]
        synced = observe("peer clock", lambda s: s["session"]["clockSynced"] and
                         s["session"]["compatiblePeers"] == 1, 30)
        if code_only:
            session = synced["session"]
            expected_name = "OpenBooth CI guest" if host else "OpenBooth CI host"
            peers = [peer for peer, name in session["names"].items()
                     if peer != session["peer"] and name == expected_name]
            assert len(peers) == 1 and (host or peers[0] == host_peer), "Expected the other acceptance probe"
            if host:
                guest_peer = peers[0]
        if args.path == "auto":
            # Give ICE its usual attempt before loading. The live app can
            # continue on relay when the direct connection is unavailable.
            try:
                observe("preferred direct carrier", lambda s: s["session"]["transportPath"] == "direct", 12)
            except TimeoutError:
                observe("relay fallback available", lambda s: s["session"]["phase"] == "joined" and
                        s["session"]["compatiblePeers"] == 1 and s["session"]["transportPath"] == "relay")
        else:
            observe("required carrier", lambda s: s["session"]["transportPath"] == args.path, 15)
        load_started = time.monotonic()
        if host:
            issue(t="load", deck=0, source=str(source))
        prepared = observe("shared track", lambda s: s["decks"][0]["ready"] and
                           (track is None or s["decks"][0]["identity"] == track["identity"]), 20)
        load_to_ready_ms = (time.monotonic() - load_started) * 1000
        deck = prepared["decks"][0]
        if track is None:
            assert re.fullmatch(r"[a-f0-9]{64}", deck["identity"])
            # In code-only mode the final comparison verifies this against the sender's fixture.
            track = {"identity": deck["identity"], "bytes": 44 + seconds * 24000 * 4}
        assert deck["sharedAnalysis"] is (not host)
        assert deck["analysisWorker"] is host and deck["gridBpm"] > 0 and deck["waveBytes"] > 0
        if not host:
            issue(t="monitor", field="cue", deck=0, on=True)
            observe("guest CUE", lambda s: s["privateCue"][0])
            issue(t="play", deck=0)
        observe("guest PLAY", lambda s: s["decks"][0]["nativePlaying"] and
                s["privateCue"][0] is (not host))
        samples = playback_samples("steady playback")
        issue(t="transport-evidence")
        route = observe("bulk carrier counters", lambda s: isinstance(s.get("transportEvidence"), dict))
        transport = route["transportEvidence"]
        actual = transport["bulk"]
        carrier_issues = []
        if args.path == "auto":
            if transport["path"] not in ("direct", "relay"):
                carrier_issues.append("no usable bulk carrier after playback")
            if host and actual["directBytes"] + actual["relayBytes"] < track["bytes"]:
                carrier_issues.append("bulk accounting did not cover the complete audio payload")
        elif transport["path"] != args.path:
            carrier_issues.append("unexpected transport path after playback")
        if args.path != "auto":
            required_key, other_key = ("directBytes", "relayBytes") if direct else ("relayBytes", "directBytes")
            if actual[other_key] != 0:
                carrier_issues.append("bulk bytes used the other carrier")
            if host and actual[required_key] < track["bytes"]:
                carrier_issues.append("required carrier did not account for the full audio payload")
        if args.path == "direct":
            links = transport["links"]
            if len(links) != 1 or links[0]["path"] != "direct":
                carrier_issues.append("expected one direct peer")
            elif "relay" in (links[0].get("localType"), links[0].get("remoteType")):
                carrier_issues.append("selected relay candidate")
        recovery = recover_room(host_peer) if args.recover else None
        reconnect_span = (samples[-1]["recordingFrame"], recovery["samples"][0]["recordingFrame"]) if recovery else None
        succession, continuous_span = test_automatic_succession(host_peer) if args.succession else (None, None)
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
            "programme": wav_evidence(out / "capture.wav", final["recordingReport"], continuous_span, reconnect_span),
            "controls": {key: final["session"][key] for key in ("receivedControls", "lateControls", "lateControlMaxMs")},
            "samples": samples,
            "recovery": recovery,
            "succession": succession,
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


def alignment_differences(host_samples, guest_samples):
    differences = []
    for h in host_samples:
        g = min(guest_samples, key=lambda row: abs(row["sessionMs"] - h["sessionMs"]))
        separation = h["sessionMs"] - g["sessionMs"]
        if abs(separation) <= 150:
            guest_at_host = g["nativePosition"] + separation * g["rate"] / 1000
            differences.append(abs(h["nativePosition"] - guest_at_host) * 1000)
    assert len(differences) >= 5, "Insufficient overlapping native playhead samples"
    return differences


def required_programme_span(report, key):
    programme = report["programme"]
    span = programme.get(key, {})
    window = programme["rate"] // 100
    frames = span.get("frames", 0)
    channels = span.get("minimumChannelRms", [])
    assert (window > 0 and frames >= window and span.get("windowFrames") == window
            and span.get("windows") == (frames + window - 1) // window
            and len(channels) == 2
            and all(math.isfinite(level) and level > PROGRAMME_RMS_FLOOR for level in channels)), (
        f"{report['role']} is missing 10 ms stereo programme evidence for {key}")
    return span


def compare(host_path, guest_path, out, expect_recovery=False, expect_succession=False, expect_exe=None,
            expected_endpoint_sha256=None):
    host, guest = read(host_path), read(guest_path)
    assert host["status"] == guest["status"] == "PASS"
    assert (host["role"], guest["role"]) == ("host", "guest")
    expected_digest = hashlib.sha256(expect_exe.read_bytes()).hexdigest() if expect_exe else None
    expected_by_role = expected_endpoint_sha256
    if expected_digest is not None:
        expected_by_role = dict(host=expected_digest, guest=expected_digest)
    if expected_by_role is not None:
        for role, report in (("host", host), ("guest", guest)):
            if report.get("exeSha256") != expected_by_role[role]:
                raise SystemExit(f"The {role} report does not match the specified OpenBooth executable.")
    for key in ("track", "analysisHash", "gridBpm", "gridOrigin", "path"):
        assert host[key] == guest[key], key
    differences = alignment_differences(host["samples"], guest["samples"])
    recovery = None
    if expect_recovery:
        assert host.get("recovery") and guest.get("recovery"), "Both clients must exercise recovery"
    if host.get("recovery") or guest.get("recovery"):
        h, g = host.get("recovery"), guest.get("recovery")
        assert h and g, "Both clients must exercise recovery"
        assert h["guestIsAuthority"] and g["guestIsAuthority"] and h["sharedFader"] == g["sharedFader"]
        recovered = alignment_differences(h["samples"], g["samples"])
        routes = {role: sorted({row.get("carrier", "unreported") for row in r["samples"]})
                  for role, r in (("host", h), ("guest", g))}
        recovery = {"reconnectMs": g["reconnectMs"], "matchedSamples": len(recovered),
                    "maxNativeDifferenceMs": max(recovered), "differencesMs": recovered,
                    "carriers": routes, "directThroughoutSampleWindow": all(v == ["direct"] for v in routes.values())}
        recovery["programme"] = {role: required_programme_span(report, "reconnectSpan")
                                 for role, report in (("host", host), ("guest", guest))}
    succession = None
    if expect_succession or host.get("succession") or guest.get("succession"):
        assert host["succession"]["isolatedAuthority"] and guest["succession"]["authorityDisconnected"]
        succession = {**host["succession"], "programme": required_programme_span(host, "continuousSpan")}
    carrier_issues = {role: report.get("carrierIssues", []) for role, report in (("host", host), ("guest", guest))}
    alignment_passed = max(differences) <= 50 and (recovery is None or recovery["maxNativeDifferenceMs"] <= 50)
    carrier_passed = not any(carrier_issues.values())
    result = {
        "status": "PASS" if alignment_passed and carrier_passed else "FAIL",
        "alignmentPassed": alignment_passed, "carrierPassed": carrier_passed,
        "carrierIssues": carrier_issues,
        "initialCarriers": {
            role: {
                "sampled": sorted({row["carrier"] for row in report["samples"]}),
                "bulkBytes": report["transport"]["bulk"],
            }
            for role, report in (("host", host), ("guest", guest))
        },
        "matchedSamples": len(differences), "maxNativeDifferenceMs": max(differences),
        "differencesMs": differences,
        "recovery": recovery,
        "succession": succession,
    }
    if expected_digest is not None:
        result["expectedExecutableSha256"] = expected_digest
    if expected_by_role is not None:
        result["expectedEndpointExecutableSha256"] = expected_by_role
    write(out, result)
    assert result["status"] == "PASS", result


def paired_rehearsal(args):
    args.out.mkdir(parents=True, exist_ok=False)
    host, guest = args.out / "host", args.out / "guest"
    with tempfile.TemporaryDirectory(prefix="room-rendezvous-", dir=args.out) as scratch:
        rendezvous = Path(scratch) / "room.json"

        def role(name, output):
            return argparse.Namespace(**{**vars(args), "role": name, "out": output, "rendezvous": rendezvous})

        with ThreadPoolExecutor(max_workers=2) as pool:
            hosting = pool.submit(app_probe, role("host", host))

            def room_available():
                if hosting.done():
                    hosting.result()
                return rendezvous.exists()

            wait(room_available, "same-workstation host room", 25)
            joining = pool.submit(app_probe, role("guest", guest))
            joining.result()
            hosting.result()

    combined = args.out / "result.json"
    compare(host / "result.json", guest / "result.json", combined, args.recover, args.succession,
            expect_exe=args.exe)
    result = read(combined)
    result["scope"] = "Two actual native applications on one workstation, using software audio."
    result["publicService"] = args.service == PUBLIC_SERVICE
    result["separateNetworksTested"] = False
    write(combined, result)
    return result


def delayed_relay_rehearsal(args):
    node = args.exe.with_name("node.exe" if os.name == "nt" else "node")
    fixture_service = Path(__file__).with_name("room-test-service.mjs")
    service = subprocess.Popen([str(node), str(fixture_service), "--metrics", "--delayed-relay"],
                               stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True,
                               creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0)
    try:
        fixture = json.loads(service.stdout.readline())
        args.service = fixture["url"]
        result = paired_rehearsal(args)
        request = urllib.request.Request(args.service + "/v1/metrics", headers={
            "Authorization": "Bearer " + fixture["metricsToken"],
        })
        with urllib.request.urlopen(request, timeout=5) as response:
            metrics = json.load(response)
        result["relayTestNetwork"] = {**fixture["testNetwork"], **metrics["network"]}
        result["relayTraffic"] = metrics["traffic"]
        if not metrics["network"]["delayed"] or not metrics["traffic"]["binaryRelayPayloadBytes"]:
            result["status"] = "FAIL"
        write(args.out / "result.json", result)
        assert result["status"] == "PASS", "No delayed relay traffic observed"
        return result
    finally:
        service.stdin.close()
        try:
            service.wait(timeout=8)
        except subprocess.TimeoutExpired:
            service.kill()
            service.wait(timeout=5)


def main():
    parser = argparse.ArgumentParser()
    modes = parser.add_subparsers(dest="role", required=True)
    for role in ("host", "guest", "pair"):
        mode = modes.add_parser(role)
        for arg in ("exe", "out"):
            mode.add_argument(f"--{arg}", type=lambda value: Path(value).resolve(), required=True)
        if role == "host":
            mode.add_argument("--rendezvous", type=Path, help="Write a private fixture invitation instead of printing the room code")
        if role == "guest":
            invitation = mode.add_mutually_exclusive_group(required=True)
            invitation.add_argument("--rendezvous", type=Path)
            invitation.add_argument("--room-code", type=room_code, help="Code printed by a standalone host probe")
        mode.add_argument("--service", dest="service", default=PUBLIC_SERVICE)
        mode.add_argument("--path", choices=("auto", "direct", "relay"), default="relay")
        mode.add_argument("--recover", action="store_true", help="Reconnect the guest and hand off authority during playback")
        mode.add_argument("--succession", action="store_true", help="Also disconnect the new authority during playback")
    delayed = modes.add_parser("delayed-relay", help="Run both booths with a delayed local relay")
    for arg in ("exe", "out"):
        delayed.add_argument(f"--{arg}", type=lambda value: Path(value).resolve(), required=True)
    delayed.set_defaults(path="relay", recover=True, succession=False)
    summary = modes.add_parser("compare")
    for arg in ("host", "guest", "out"):
        summary.add_argument(f"--{arg}", type=Path, required=True)
    summary.add_argument("--expect-recovery", action="store_true")
    summary.add_argument("--expect-succession", action="store_true")
    summary.add_argument("--expect-exe", type=Path, help="Require both reports to match the same executable")
    for role in ("host", "guest"):
        summary.add_argument(f"--expect-{role}-sha256", type=executable_digest,
                             help=f"Require the {role} report to match this executable SHA-256")
    args = parser.parse_args()
    if args.role == "compare":
        endpoint_digests = None
        if args.expect_host_sha256 or args.expect_guest_sha256:
            if args.expect_exe or not (args.expect_host_sha256 and args.expect_guest_sha256):
                summary.error("Pass both endpoint SHA-256 values together and omit --expect-exe")
            endpoint_digests = dict(host=args.expect_host_sha256, guest=args.expect_guest_sha256)
        compare(args.host, args.guest, args.out, args.expect_recovery or args.expect_succession,
                args.expect_succession, expect_exe=args.expect_exe, expected_endpoint_sha256=endpoint_digests)
    elif args.role == "delayed-relay":
        print(json.dumps(delayed_relay_rehearsal(args), indent=2))
    else:
        args.recover |= args.succession
        if args.role == "pair":
            print(json.dumps(paired_rehearsal(args), indent=2))
        else:
            app_probe(args)


if __name__ == "__main__":
    main()
