"""Two native clients: a room load that wins the timeline but exceeds the
receiver's decoded-audio budget must not displace the deck it replaces.

Uses a test-only lower budget so the case is deterministic without large
fixtures. Devices and shared playback alignment are not claimed.
"""
import argparse, hashlib, importlib, json, pathlib, time

room_probe = importlib.import_module("mixed-analysis-playback-acceptance")
Booth, make_track = room_probe.Booth, room_probe.make_track
wait_for = room_probe.wait_for

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--exe", type=pathlib.Path, required=True)
parser.add_argument("--out", type=pathlib.Path, required=True)
parser.add_argument("--observe", action="store_true", help="record a failing base build instead of asserting")
args = parser.parse_args()
exe, out = args.exe.resolve(strict=True), args.out.resolve()
out.mkdir(parents=True, exist_ok=True)

def prepared(title, bpm):
    import base64
    return dict(title=title, prepared=True, bpm=bpm, firstBeatSec=.125, key="6A", variable=False,
                beats=[], hotCues=[dict(hotCue=1, timeSec=1.0, comment=title, color=dict(r=255,g=40,b=20))],
                threeBand=base64.b64encode(bytes([30, 60, 90]) * 100).decode())

original = make_track(out / "original.wav", 24000, 10, 220)
other = make_track(out / "other.wav", 24000, 4, 330)
replacement = make_track(out / "replacement.wav", 24000, 10, 440)
newer = make_track(out / "newer.wav", 24000, 3, 550)
replacement2 = make_track(out / "replacement2.wav", 24000, 10, 660)
ids = {p: hashlib.sha256(p.read_bytes()).hexdigest() for p in (original, other, replacement, newer, replacement2)}
budget = 2_400_000

def deck(booth, index=0):
    return booth.report()["decks"][index]

def row(booth, index=0):
    d = deck(booth, index)
    return {key: d[key] for key in ("identity", "nativeTrackId", "position", "gridBpm", "gridOrigin",
        "cueBank", "unloadCalls", "uploadCalls", "publishCalls", "retryVisible", "metadata", "metadataTooltip")}

def wait_decision(booth, identity, message, seconds=12):
    return wait_for(lambda: (True if deck(booth)["identity"] == identity else
        True if message in booth.report().get("message", "") or message in deck(booth)["metadataTooltip"] else None),
        "receiver memory decision", seconds=seconds)

checks = {}
evidence = {}
booths = []
with (out / "service.log").open("w", encoding="utf-8") as log:
    import subprocess, os
    service = subprocess.Popen([str(exe.with_name("node.exe")),
                                str(pathlib.Path(__file__).with_name("room-test-service.mjs").resolve())],
                               stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log,
                               creationflags=subprocess.CREATE_NO_WINDOW)
    try:
        url = json.loads(service.stdout.readline())["url"]
        room = None
        for name in ("a", "b"):
            booth = Booth(name, out, exe, url, room, True, False)
            booths.append(booth)
            ready = wait_for(lambda: (r if (r := booth.report())["recording"] and
                                      r["session"]["phase"] == "joined" else None), "room ready")
            room = ready["session"]["room"]
        host, guest = booths
        wait_for(lambda: all(booth.report()["session"]["clockSynced"] for booth in booths), "clock ready")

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

        guest.command(t="memory-budget", bytes=budget)
        wait_for(lambda: guest.report()["decodedAudioBudgetForTest"] == budget, "test budget")
        before = row(guest)
        before_other = row(guest, 1)
        before_prepare = guest.report()["preparationCallbacks"]
        before_uploads = guest.report()["decks"][0]["uploadCalls"]
        checks["before"] = before

        host.command(t="load", deck=0, source=str(replacement), preparation=prepared("Replacement", 126))
        wait_decision(guest, ids[replacement], "Not enough deck audio memory")
        time.sleep(.35)
        blocked = row(guest)
        evidence["BlockedReplacement"] = {"before": before, "after": blocked,
            "message": guest.report()["message"], "preparationCallbacks": guest.report()["preparationCallbacks"]}
        checks["blockedIdentityKept"] = blocked["identity"] == before["identity"] == ids[original]
        checks["blockedNativeKept"] = blocked["nativeTrackId"] == before["nativeTrackId"]
        checks["blockedGeometryKept"] = all(blocked[key] == before[key] for key in ("position", "gridBpm", "gridOrigin", "cueBank"))
        checks["blockedNoUnloadUpload"] = blocked["unloadCalls"] == before["unloadCalls"] and blocked["uploadCalls"] == before["uploadCalls"]
        checks["blockedRetryVisible"] = bool(blocked["retryVisible"])
        checks["blockedMessage"] = "Not enough deck audio memory" in (guest.report()["message"] + blocked["metadataTooltip"])
        checks["blockedNoDecode"] = guest.report()["preparationCallbacks"] == before_prepare
        checks["otherDeckKept"] = all(deck(guest, 1)[key] == before_other[key] for key in ("identity", "nativeTrackId", "gridBpm", "gridOrigin", "cueBank", "unloadCalls", "uploadCalls"))
        checks["otherDeckPlaying"] = deck(guest, 1)["nativePlaying"] and deck(host, 1)["nativePlaying"]
        checks["recordingUninterrupted"] = guest.report()["recording"] and not guest.report()["recordingReport"]["sourceInterrupted"]
        if not args.observe:
            assert all(checks[key] for key in ("blockedIdentityKept", "blockedNativeKept", "blockedGeometryKept",
                                               "blockedNoUnloadUpload", "blockedRetryVisible", "blockedMessage", "blockedNoDecode",
                                               "otherDeckKept", "otherDeckPlaying", "recordingUninterrupted")), checks

        # Retry without freeing capacity stays blocked.
        guest.command(t="retry-transfer", deck=0)
        time.sleep(.4)
        retried = row(guest)
        checks["retryStillBlocked"] = retried["identity"] == ids[original] and retried["uploadCalls"] == before_uploads
        evidence["RetryStillBlocked"] = retried

        # A newer room load that fits supersedes the blocked one.
        host.command(t="load", deck=0, source=str(newer), preparation=prepared("Newer", 128))
        wait_for(lambda: deck(guest)["identity"] == ids[newer] and deck(guest)["ready"], "newer load installed")
        checks["newerRevives"] = True

        # Block again, then free the other deck; the retained decoded asset is
        # reused without a second transfer or decode.
        host.command(t="load", deck=0, source=str(replacement2), preparation=prepared("Replacement 2", 130))
        wait_decision(guest, ids[replacement2], "Not enough deck audio memory")
        time.sleep(.3)
        blocked2 = row(guest)
        prepare2 = guest.report()["preparationCallbacks"]
        checks["secondBlocked"] = blocked2["identity"] == ids[newer]
        guest.command(t="unload", deck=1)
        wait_for(lambda: deck(guest)["identity"] == ids[replacement2] and deck(guest)["ready"], "recovery after eject")
        checks["ejectRecovers"] = True
        checks["ejectNoDuplicateDecode"] = guest.report()["preparationCallbacks"] == prepare2
        evidence["EjectRecovery"] = {"before": blocked2, "after": row(guest),
            "preparationCallbacks": guest.report()["preparationCallbacks"]}

        result = {"status": "PASS" if all(checks.values()) else "FAIL", "checks": checks, "evidence": evidence,
                  "budget": budget,
                  "scope": "Two native apps on an isolated loopback room service with source-software output and a test-only decoded-audio budget; no device, WAN or listening claim."}
    except Exception as exc:
        result = {"status": "FAIL", "error": str(exc), "checks": checks, "evidence": evidence,
                  "budget": budget}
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
