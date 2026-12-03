"""Two native clients: a room replacement that fits the intended deck set but
not the outgoing+incoming engine resident set must still install cleanly.

A probe-only budget feeds both Booth admission and the real source engine, so
the accepted path has to eject the outgoing native track before uploading.
No audio devices, WAN or listening are claimed.
"""
import argparse, array, base64, hashlib, importlib, json, math, os, pathlib, struct, subprocess, time

room_probe = importlib.import_module("mixed-analysis-playback-acceptance")
Booth, make_track = room_probe.Booth, room_probe.make_track
wait_for = room_probe.wait_for

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--exe", type=pathlib.Path, required=True)
parser.add_argument("--out", type=pathlib.Path, required=True)
args = parser.parse_args()
exe, out = args.exe.resolve(strict=True), args.out.resolve()
out.mkdir(parents=True, exist_ok=True)

budget = 3_000_000
original = make_track(out / "original.wav", 24000, 10, 220)
other = make_track(out / "other.wav", 24000, 4, 330)
replacement = make_track(out / "replacement.wav", 24000, 10, 440)
replacement2 = make_track(out / "replacement2.wav", 24000, 13, 660)
newer = make_track(out / "newer.wav", 24000, 3, 550)
ids = {p: hashlib.sha256(p.read_bytes()).hexdigest() for p in (original, other, replacement, replacement2, newer)}

def prepared(title, bpm):
    return dict(title=title, prepared=True, bpm=bpm, firstBeatSec=.125, key="6A", variable=False,
                beats=[], hotCues=[dict(hotCue=1, timeSec=1.0, comment=title, color=dict(r=255,g=40,b=20))],
                threeBand=base64.b64encode(bytes([30, 60, 90]) * 100).decode())

def read_float_wav(path):
    data = path.read_bytes()
    if data[:4] != b"RIFF" or data[8:12] != b"WAVE":
        raise AssertionError("programme is not a RIFF/WAVE file")
    at = 12
    fmt = payload = None
    while at + 8 <= len(data):
        chunk = data[at:at + 4]
        size = struct.unpack_from("<I", data, at + 4)[0]
        body = at + 8
        if chunk == b"fmt ":
            fmt = struct.unpack_from("<HHIIHH", data, body)
        elif chunk == b"data":
            payload = data[body:body + size]
            break
        at = body + size + (size & 1)
    if fmt is None or payload is None:
        raise AssertionError("programme WAV has no fmt/data chunk")
    audio_format, channels, rate, _, _, bits = fmt
    if audio_format != 3 or bits != 32:
        raise AssertionError(f"unexpected programme format {audio_format}/{bits}")
    samples = array.array("f")
    samples.frombytes(payload[:len(payload) // 4 * 4])
    return channels, rate, samples

def deck(booth, index=0):
    return booth.report()["decks"][index]

def row(booth, index=0):
    d = deck(booth, index)
    return {key: d[key] for key in ("identity", "nativeTrackId", "position", "gridBpm", "gridOrigin",
        "cueBank", "ready", "nativePlaying", "queuedStart", "unloadCalls", "uploadCalls", "publishCalls",
        "retryVisible", "metadata", "metadataTooltip")}

def wait_identity(booth, identity, seconds=15):
    return wait_for(lambda: deck(booth)["identity"] == identity, f"identity {identity[:8]}", seconds=seconds)

checks = {}
evidence = {}
booths = []
with (out / "service.log").open("w", encoding="utf-8") as log:
    service = subprocess.Popen([str(exe.with_name("node.exe")),
                                str(pathlib.Path(__file__).with_name("room-test-service.mjs").resolve())],
                               stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log,
                               creationflags=subprocess.CREATE_NO_WINDOW)
    try:
        url = json.loads(service.stdout.readline())["url"]
        room = None
        for name in ("a", "b"):
            booth = Booth(name, out, exe, url, room, True, False,
                          decoded_audio_budget=budget if name == "b" else None)
            booths.append(booth)
            ready = wait_for(lambda: (r if (r := booth.report())["recording"] and
                                      r["session"]["phase"] == "joined" else None), "room ready")
            room = ready["session"]["room"]
        host, guest = booths
        wait_for(lambda: all(booth.report()["session"]["clockSynced"] for booth in booths), "clock ready")
        assert guest.report()["decodedAudioBudgetForTest"] == budget

        host.command(t="load", deck=0, source=str(original), preparation=prepared("Original", 120))
        wait_for(lambda: all(deck(booth)["identity"] == ids[original] and deck(booth)["ready"] for booth in booths),
                 "original installed")
        guest.command(t="load", deck=1, source=str(other), preparation=prepared("Other", 124))
        wait_for(lambda: all(deck(booth, 1)["identity"] == ids[other] and deck(booth, 1)["ready"] for booth in booths),
                 "other deck installed")
        guest.command(t="play", deck=1)
        wait_for(lambda: all(deck(booth, 1)["nativePlaying"] for booth in booths), "other deck playing")
        host.command(t="seek", deck=0, position=3.0)
        wait_for(lambda: all(abs(deck(booth)["position"] - 3.0) < .01 for booth in booths), "original positioned")
        time.sleep(.2)

        before = row(guest)
        before_other = row(guest, 1)
        before_prepare = guest.report()["preparationCallbacks"]
        evidence["before"] = {"deck0": before, "deck1": before_other}

        # old (1.92 MB) + other (0.77 MB) + replacement (1.92 MB) exceeds the
        # 3.0 MB engine cap, while other + replacement fits. Booth admission
        # therefore accepts; only ejecting the outgoing native track can make
        # the upload fit.
        host.command(t="load", deck=0, source=str(replacement), preparation=prepared("Replacement", 126))
        wait_identity(guest, ids[replacement])
        wait_for(lambda: deck(guest)["ready"] or "buffering" in guest.report()["message"].lower(),
                 "replacement ready or buffering", seconds=8)
        accepted = row(guest)
        accepted_other = row(guest, 1)
        accepted_ready = deck(guest)["ready"]
        accepted_native = deck(guest)["nativeTrackId"]
        checks["acceptedReplacement"] = accepted_ready and accepted_native not in (0, before["nativeTrackId"])
        checks["acceptedEjectedOld"] = accepted["unloadCalls"] == before["unloadCalls"] + 1
        checks["acceptedUploaded"] = accepted["uploadCalls"] == before["uploadCalls"] + 1
        checks["acceptedGeometry"] = accepted["gridBpm"] == 126 and accepted["cueBank"][0]["comment"] == "Replacement"
        checks["otherDeckKept"] = all(accepted_other[key] == before_other[key] for key in
            ("identity", "nativeTrackId", "gridBpm", "gridOrigin", "cueBank", "unloadCalls", "uploadCalls"))
        checks["otherDeckPlaying"] = accepted_other["nativePlaying"] and deck(host, 1)["nativePlaying"]
        evidence["AcceptedReplacement"] = {"after": accepted, "other": accepted_other,
            "message": guest.report()["message"], "preparationCallbacks": guest.report()["preparationCallbacks"]}
        assert all(checks[key] for key in ("acceptedReplacement", "acceptedEjectedOld", "acceptedUploaded",
                                           "acceptedGeometry", "otherDeckKept", "otherDeckPlaying")), checks

        # Finalize the receiver's programme WAV while the other deck is playing.
        guest.command(t="finish-recording")
        wait_for(lambda: not guest.report()["recording"] and not guest.report()["recordFinalizing"], "recording finalized", 10)
        report = guest.report()
        wav = out / "b.wav"
        wait_for(lambda: wav.exists() and wav.stat().st_size > 0, "programme wav", 10)
        channels, rate, samples = read_float_wav(wav)
        frames = len(samples) // channels
        peak = max((abs(v) for v in samples), default=0.0)
        rms = math.sqrt(sum(v * v for v in samples) / max(1, len(samples)))
        written = report["recordingReport"]["writtenFrames"]
        checks["wavProgramme"] = channels == 2 and rate > 0 and frames > 0 and peak > .01 and rms > .001
        checks["wavDuration"] = frames == written and frames / rate > 1.0
        checks["wavZeroDropped"] = report["recordingReport"]["droppedFrames"] == 0
        evidence["ProgrammeWav"] = {"channels": channels, "rate": rate, "frames": frames,
            "durationSec": frames / rate, "peak": peak, "rms": rms,
            "writtenFrames": written, "droppedFrames": report["recordingReport"]["droppedFrames"]}
        assert all(checks[key] for key in ("wavProgramme", "wavDuration", "wavZeroDropped")), checks

        # A larger replacement exceeds the intended set after excluding the
        # old target, so admission blocks and the deck stays untouched.
        blocked_before = row(guest)
        blocked_other = row(guest, 1)
        blocked_prepare = guest.report()["preparationCallbacks"]
        host.command(t="load", deck=0, source=str(replacement2), preparation=prepared("Replacement 2", 130))
        wait_for(lambda: "Not enough deck audio memory" in (guest.report()["message"] + deck(guest)["metadataTooltip"]),
                 "receiver admission blocked", 10)
        time.sleep(.25)
        blocked = row(guest)
        checks["blockedIdentityKept"] = blocked["identity"] == blocked_before["identity"] == ids[replacement]
        checks["blockedNativeKept"] = blocked["nativeTrackId"] == blocked_before["nativeTrackId"]
        checks["blockedGeometryKept"] = all(blocked[key] == blocked_before[key] for key in ("position", "gridBpm", "gridOrigin", "cueBank"))
        checks["blockedNoEjectUpload"] = blocked["unloadCalls"] == blocked_before["unloadCalls"] and blocked["uploadCalls"] == blocked_before["uploadCalls"]
        checks["blockedRetryVisible"] = bool(blocked["retryVisible"])
        checks["otherDeckStillPlaying"] = blocked_other["nativePlaying"] and deck(host, 1)["nativePlaying"]
        evidence["BlockedReplacement"] = {"before": blocked_before, "after": blocked, "other": blocked_other,
            "message": guest.report()["message"], "preparationCallbacks": guest.report()["preparationCallbacks"]}
        assert all(checks[key] for key in ("blockedIdentityKept", "blockedNativeKept", "blockedGeometryKept",
                                           "blockedNoEjectUpload", "blockedRetryVisible", "otherDeckStillPlaying")), checks

        # Queue a transport on the outgoing deck view, then reopen receiver
        # audio. The stale retained view must not upload or start; the other
        # deck resumes through room reconciliation.
        queued_at = host.report()["session"]["sessionNow"] + 5000
        guest.command(t="scheduled-transport", deck=0, pos=1.0, rate=1.0, playing=True,
                      launch=False, seamless=False, ramp=False, at=queued_at)
        wait_for(lambda: all(deck(b)["queuedStart"] for b in booths), "queued outgoing transport")
        guest.command(t="restart-audio")
        wait_for(lambda: guest.report()["audioReady"], "receiver audio resumed", 15)
        wait_for(lambda: deck(guest, 1)["ready"] and deck(guest, 1)["nativePlaying"], "other deck resumed", 15)
        time.sleep(.4)
        restarted = row(guest)
        checks["restartNoStaleUpload"] = restarted["uploadCalls"] == blocked["uploadCalls"]
        checks["restartStaleIdle"] = restarted["identity"] == ids[replacement] and not restarted["nativePlaying"]
        checks["restartOtherResumed"] = deck(guest, 1)["ready"] and deck(guest, 1)["nativePlaying"]
        if restarted["queuedStart"]:
            time.sleep(max(0.0, (queued_at - guest.report()["session"]["sessionNow"]) / 1000 + .5))
        if restarted["queuedStart"]:
            time.sleep(max(0.0, (queued_at - guest.report()["session"]["sessionNow"]) / 1000 + .5))
        checks["queuedOutgoingNeverPlayed"] = (not deck(guest)["nativePlaying"] and
                                                deck(guest)["identity"] == ids[replacement])
        checks["queuedCleared"] = not deck(guest)["queuedStart"]
        if deck(host)["nativePlaying"]:
            host.command(t="play", deck=0)
            wait_for(lambda: not deck(host)["nativePlaying"], "host queued start paused", 10)
        evidence["AudioRestart"] = {"blocked": blocked, "restarted": restarted,
            "queuedStart": restarted["queuedStart"], "queuedCleared": deck(guest)["queuedStart"] == False}
        assert all(checks[key] for key in ("restartNoStaleUpload", "restartStaleIdle", "restartOtherResumed",
                                            "queuedOutgoingNeverPlayed", "queuedCleared")), checks

        # Retry and reconnect while blocked: admission is rechecked, but no
        # transfer/decode or stale replacement is revived.
        post_block = guest.report()["preparationCallbacks"]
        guest.command(t="retry-transfer", deck=0)
        time.sleep(.35)
        retry = row(guest)
        guest.command(t="reconnect")
        time.sleep(.5)
        reconnect = row(guest)
        checks["retryStillBlocked"] = retry["identity"] == ids[replacement] and retry["uploadCalls"] == blocked["uploadCalls"]
        checks["reconnectKeepsBlocked"] = reconnect["identity"] == ids[replacement] and reconnect["uploadCalls"] == blocked["uploadCalls"]
        checks["retryNoDuplicateDecode"] = guest.report()["preparationCallbacks"] == post_block
        evidence["RetryReconnect"] = {"retry": retry, "reconnect": reconnect,
            "preparationCallbacks": guest.report()["preparationCallbacks"]}
        assert all(checks[key] for key in ("retryStillBlocked", "reconnectKeepsBlocked", "retryNoDuplicateDecode")), checks

        # A newer room load that fits supersedes the blocked replacement. It
        # must install the newer identity, not resurrect replacement2.
        host.command(t="load", deck=0, source=str(newer), preparation=prepared("Newer", 128))
        wait_for(lambda: deck(guest)["identity"] == ids[newer] and deck(guest)["ready"], "newer installed", 12)
        checks["newerRevives"] = True
        checks["newerNotStale"] = deck(guest)["identity"] != ids[replacement2]

        # Block again, then eject the other deck. The retained decoded asset
        # is reused; no second transfer/decode and no stale resurrection.
        host.command(t="load", deck=0, source=str(replacement2), preparation=prepared("Replacement 2b", 132))
        wait_for(lambda: "Not enough deck audio memory" in (guest.report()["message"] + deck(guest)["metadataTooltip"]),
                 "second admission blocked", 10)
        time.sleep(.25)
        second = row(guest)
        second_prepare = guest.report()["preparationCallbacks"]
        guest.command(t="unload", deck=1)
        wait_for(lambda: deck(guest)["identity"] == ids[replacement2] and deck(guest)["ready"], "recovery after eject", 12)
        checks["ejectRecovers"] = True
        checks["ejectNoDuplicateDecode"] = guest.report()["preparationCallbacks"] == second_prepare
        evidence["EjectRecovery"] = {"before": second, "after": row(guest),
            "preparationCallbacks": guest.report()["preparationCallbacks"]}

        result = {"status": "PASS" if all(checks.values()) else "FAIL", "checks": checks, "evidence": evidence,
                  "budget": budget, "scope": "Two native apps on an isolated loopback room service with source-software output and one probe-only decoded-audio budget shared by Booth admission and the source engine; no device, WAN or listening claim."}
    except Exception as exc:
        result = {"status": "FAIL", "error": str(exc), "checks": checks, "evidence": evidence, "budget": budget}
    finally:
        for booth in booths:
            if booth.process.poll() is None:
                booth.process.kill(); booth.process.wait(timeout=5)
        if service.poll() is None:
            service.stdin.close()
            try: service.wait(timeout=5)
            except subprocess.TimeoutExpired: service.kill(); service.wait(timeout=5)

(out / "result.json").write_text(json.dumps(result, indent=2))
print(json.dumps(result, indent=2))
