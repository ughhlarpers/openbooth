"""Verify that an invalid or superseded room replacement leaves the loaded deck in place."""

import argparse
import base64
import hashlib
import importlib
import json
from pathlib import Path
import struct
import subprocess
import time
import wave

room_probe = importlib.import_module("mixed-analysis-playback-acceptance")
Booth, make_track = room_probe.Booth, room_probe.make_track
programme_evidence, wait_for = room_probe.programme_evidence, room_probe.wait_for


def prepared(title, bpm):
    return dict(title=title, prepared=True, bpm=bpm, firstBeatSec=.125, key="6A", variable=False,
                beats=[], hotCues=[dict(hotCue=1, timeSec=1.25, comment=title)],
                threeBand=base64.b64encode(bytes([30, 60, 90]) * 1500).decode())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--direct", action="store_true")
    args = parser.parse_args()
    exe, out = args.exe.resolve(strict=True), args.out.resolve()
    out.mkdir(parents=True)
    original = make_track(out / "original.wav", 24000, 45, 220)
    valid = make_track(out / "replacement.wav", 24000, 35, 440)
    library_track = make_track(out / "library-selection.wav", 24000, 20, 550)
    slow = make_track(out / "unprepared.wav", 48000, 180, 330)
    exit_candidate = make_track(out / "unprepared-on-exit.wav", 48000, 180, 550)
    corrupt = out / "corrupt.wav"
    corrupt.write_bytes(b"invalid WAV")
    unsupported_rate = out / "unsupported-rate.wav"
    with wave.open(str(unsupported_rate), "wb") as wav:
        wav.setparams((2, 2, 4000, 0, "NONE", "not compressed"))
        wav.writeframes(struct.pack("<hh", 1000, -1000) * 4000)
    original_id = hashlib.sha256(original.read_bytes()).hexdigest()
    valid_id = hashlib.sha256(valid.read_bytes()).hexdigest()
    library_id = hashlib.sha256(library_track.read_bytes()).hexdigest()
    profile = out / "b-profile" / "SyzygyNativePreview"
    grid = profile / "grids-v1" / f"{valid_id}.json"
    grid.parent.mkdir(parents=True)
    grid.write_text(json.dumps(dict(bpm=128, origin=.375, variable=False, beats=[])), encoding="utf-8")
    cue = profile / "solo-cues-v1" / valid_id / "1.json"
    cue.parent.mkdir(parents=True)
    saved_cue = dict(timeSec=2., comment="Saved entry", color=dict(r=40, g=180, b=160))
    cue.write_text(json.dumps(dict(cue=saved_cue)), encoding="utf-8")

    def deck(booth):
        return booth.report()["decks"][0]

    def playback(expected):
        return all(deck(booth)["nativePlaying"] == expected for booth in booths)

    checks = {}
    result = {"status": "FAIL", "checks": checks}
    booths = []
    with (out / "service.log").open("w", encoding="utf-8") as log:
        service = subprocess.Popen([str(exe.with_name("node.exe")),
                                    str(Path(__file__).with_name("room-test-service.mjs").resolve())],
                                   stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log,
                                   creationflags=subprocess.CREATE_NO_WINDOW)
        try:
            url = json.loads(service.stdout.readline())["url"]
            room = None
            for name in ("a", "b"):
                booth = Booth(name, out, exe, url, room, args.direct, False)
                booths.append(booth)
                ready = wait_for(lambda: (r if (r := booth.report())["recording"] and
                                          r["session"]["phase"] == "joined" else None), "room ready")
                assert ready["sourceSoftware"] and not ready["audioDeviceOpened"]
                room = ready["session"]["room"]
            host, guest = booths
            expected_path = "direct" if args.direct else "relay"
            wait_for(lambda: all(booth.report()["session"]["clockSynced"] and
                                 booth.report()["session"]["transportPath"] == expected_path
                                 for booth in booths), "clock and carrier ready")
            host.command(t="load", deck=0, source=str(original), preparation=prepared("Original", 120))
            wait_for(lambda: all(deck(booth)["ready"] and deck(booth)["identity"] == original_id for booth in booths),
                     "original installed in both booths")
            host.command(t="seek", deck=0, position=4.25)
            wait_for(lambda: all(abs(deck(booth)["position"] - 4.25) < .001 for booth in booths), "original positioned")
            fields = ("identity", "nativeTrackId", "gridBpm", "gridOrigin", "cueBank", "waveBytes", "loop",
                      "unloadCalls", "uploadCalls", "publishCalls")

            def snapshot():
                rows = {booth.name: deck(booth) for booth in booths}
                return {name: {key: row[key] for key in fields} for name, row in rows.items()}

            before = snapshot()
            for source in (out / "missing.wav", corrupt, unsupported_rate):
                previous_error = deck(guest)["metadataTooltip"]
                guest.command(t="load", deck=0, source=str(source))
                wait_for(lambda: guest.report()["commandId"] == len(guest.commands), "failed load acknowledged")
                wait_for(lambda: (row := deck(guest))["metadata"].startswith("Load failed") and
                         row["metadataTooltip"] and row["metadataTooltip"] != previous_error and
                         all(deck(booth)["ready"] for booth in booths), "failed replacement reported")
                after = snapshot()
                if source == unsupported_rate:
                    assert "sample rate" in deck(guest)["metadataTooltip"]
                checks[source.stem] = {"before": before, "after": after}
                assert before == after, f"{source.stem}: failed replacement changed the live deck"
                assert all(abs(deck(booth)["position"] - 4.25) < .001 for booth in booths)

            guest.command(t="load", deck=0, source=str(slow))
            wait_for(lambda: "Preparing replacement" in guest.report()["message"], "replacement staged in background")
            assert snapshot() == before
            host.command(t="play", deck=0)
            wait_for(lambda: playback(True), "old deck starts on both booths while staging")
            first = {booth.name: booth.report()["recordingReport"]["acceptedFrames"] for booth in booths}
            wait_for(lambda: "Replacement cancelled because the deck is in use" in guest.report()["message"],
                     "remote playback prevents replacement commit")
            assert snapshot() == before and playback(True)
            time.sleep(.3)
            last = {booth.name: booth.report()["recordingReport"]["acceptedFrames"] for booth in booths}
            checks["remotePlayDuringPreparation"] = {"before": before, "after": snapshot()}

            host.command(t="play", deck=0)
            wait_for(lambda: playback(False), "previous deck paused")
            paused = {booth.name: deck(booth)["position"] for booth in booths}
            guest.command(t="simulate-registration-failure", deck=0)
            guest.command(t="load", deck=0, source=str(valid), preparation=prepared("Replacement", 126))
            rejected = wait_for(lambda: next((e for e in guest.report()["transferEvents"]
                                             if e["t"] == "track-error" and e["operation"] == "register"), None),
                                "replacement registration rejected")
            wait_for(lambda: deck(guest)["ready"] and deck(guest)["metadata"].startswith("Load failed"),
                     "registration error displayed on retained deck")
            after_registration_error = snapshot()
            checks["failedRegistration"] = {"before": before, "after": after_registration_error,
                                            "pausedPositions": paused, "event": rejected}
            assert all(after_registration_error[name][field] == before[name][field]
                       for name in before for field in fields if field != "publishCalls"), \
                "Registration failure replaced or re-uploaded the native deck"
            assert all(abs(deck(booth)["position"] - paused[booth.name]) < .001 for booth in booths)
            guest.command(t="simulate-registration-replay", deck=0, event=rejected)
            guest.command(t="load", deck=0, source=str(valid), preparation=prepared("Replacement", 126))
            wait_for(lambda: all(deck(booth)["ready"] and deck(booth)["identity"] == valid_id for booth in booths),
                     "next valid replacement installed")
            checks["validReplacement"] = snapshot()
            assert all(row["gridBpm"] == 128 and row["gridOrigin"] == .375 and row["cueBank"][0] == saved_cue and
                       row["nativeTrackId"] != before[name]["nativeTrackId"]
                       for name, row in checks["validReplacement"].items())
            assert playback(False)
            host.command(t="load", deck=0, source=str(valid), preparation=prepared("Different library", 121))
            wait_for(lambda: "already loaded" in host.report()["message"], "same room track recognized")
            assert snapshot() == checks["validReplacement"]
            checks["sameTrackKeepsDeckAndGrid"] = snapshot()

            root = str(out / "library")
            content_id = "fixture-library-selection"
            selection = dict(t="library-load", deck=0, root=root, id=1, contentId=content_id)
            guest.batch(
                dict(t="hold-room-registration"),
                dict(t="load", deck=0, source=str(original), preparation=prepared("Superseded file", 120)),
            )
            wait_for(lambda: any(e["t"] == "track-registered" and e["identity"] == original_id
                                 for e in guest.report()["transferEvents"]),
                     "old file registration has returned and is held")
            before_library = snapshot()
            assert all(row["identity"] == valid_id for row in before_library.values())
            guest.batch(
                dict(t="library-resolve", root=root, map={"1": dict(contentId=content_id,
                     preparation=dict(prepared("Library selection", 134), audio=str(library_track)))}),
                dict(t="library-hold"),
                selection,
                dict(t="release-room-registration"),
            )
            wait_for(lambda: guest.report()["commandId"] == len(guest.commands)
                     and deck(guest)["preflightStarts"] > 0, "latest library request held before resolving")
            while_held = snapshot()
            checks["librarySupersedesStagedFile"] = {"whileHeld": while_held}
            assert while_held == before_library, "Superseded file replaced the deck during library lookup"
            guest.command(t="library-release")
            wait_for(lambda: all(deck(booth)["ready"] and deck(booth)["identity"] == library_id for booth in booths),
                     "latest library choice installed on both booths")
            library_replacement = snapshot()
            checks["librarySupersedesStagedFile"]["afterRelease"] = library_replacement
            assert all(row["gridBpm"] == 134 and row["cueBank"][0]["comment"] == "Library selection"
                       for row in library_replacement.values())

            on_air_selection = "fixture-on-air-selection"
            prior_preflights = deck(guest)["preflightStarts"]
            guest.batch(
                dict(t="library-resolve", root=root, map={"2": dict(contentId=on_air_selection,
                     preparation=dict(prepared("Cancelled library selection", 120), audio=str(original)))}),
                dict(t="library-hold"),
                dict(t="library-load", deck=0, root=root, id=2, contentId=on_air_selection),
            )
            wait_for(lambda: deck(guest)["preflightStarts"] == prior_preflights + 1 and
                     "Resolving library selection" in guest.report()["message"], "library replacement lookup held")
            host.command(t="play", deck=0)
            wait_for(lambda: playback(True), "both decks start during library lookup")
            before_release = {booth.name: booth.report()["recordingReport"]["acceptedFrames"] for booth in booths}
            guest.command(t="library-release")
            message = "Replacement cancelled because the deck is in use"
            wait_for(lambda: message in guest.report()["message"], "library replacement cancellation shown")
            wait_for(lambda: all(booth.report()["recordingReport"]["acceptedFrames"] > before_release[booth.name]
                                 for booth in booths), "recording advances after library cancellation")
            after_release = snapshot()
            assert after_release == library_replacement and playback(True)
            checks["remotePlayDuringLibraryLookup"] = {"message": message, "after": after_release}
            host.command(t="play", deck=0)
            wait_for(lambda: playback(False), "both decks paused after library cancellation")

            launch_at = host.report()["session"]["sessionNow"] + 2300
            host.command(t="scheduled-transport", deck=0, pos=3., rate=1., playing=True,
                         launch=False, seamless=False, ramp=False, at=launch_at)
            wait_for(lambda: all(deck(booth)["queuedStart"] for booth in booths) and playback(False),
                     "both booths have a queued launch")
            starts = deck(guest)["preflightStarts"]
            guest.command(t="load", deck=0, source=str(valid), preparation=prepared("Rejected file", 126))
            wait_for(lambda: "Cancel queued playback before loading" in guest.report()["message"],
                     "file load refused during queued launch", seconds=2)
            guest.command(**selection)
            wait_for(lambda: guest.report()["commandId"] == len(guest.commands), "queued library drop acknowledged")
            assert "Cancel queued playback before loading" in guest.report()["message"]
            assert deck(guest)["preflightStarts"] == starts
            assert snapshot() == library_replacement
            wait_for(lambda: playback(True), "queued launch starts on both original decks")
            assert snapshot() == library_replacement
            checks["queuedLaunchRejectsFileAndLibrary"] = snapshot()
            host.command(t="play", deck=0)
            wait_for(lambda: playback(False), "both decks paused after queued launch")

            def spare(booth):
                return booth.report()["decks"][1]

            first_files = len(guest.report()["transferEvents"])
            guest.batch(
                dict(t="hold-room-registration"),
                dict(t="load", deck=1, source=str(original), preparation=prepared("Old first load", 120)),
            )
            wait_for(lambda: any(event["t"] == "track-registered" and event["identity"] == original_id
                                 for event in guest.report()["transferEvents"][first_files:]),
                     "empty-deck file registration is held")
            assert not spare(host)["identity"] and not spare(guest)["ready"]
            swap_id = "fixture-spare-deck-selection"
            guest.batch(
                dict(t="library-resolve", root=root, map={"3": dict(contentId=swap_id,
                     preparation=dict(prepared("New first load", 128), audio=str(valid)))}),
                dict(t="library-hold"),
                dict(t="library-load", deck=1, root=root, id=3, contentId=swap_id),
                dict(t="release-room-registration"),
            )
            wait_for(lambda: guest.report()["commandId"] == len(guest.commands) and
                     guest.report()["pendingPublications"] == 0, "late first registration consumed")
            assert not spare(guest)["identity"], "Superseded first file stayed on the guest deck"
            assert not any(f.get("deck") == 1 and f.get("identity") == original_id
                           for f in guest.report()["session"]["deckFacts"]), "Superseded first file reached the room"
            guest.command(t="library-release")
            wait_for(lambda: all(spare(booth)["ready"] and spare(booth)["identity"] == valid_id for booth in booths),
                     "newer library choice wins on the empty deck")
            spare_fields = ("identity", "nativeTrackId", "gridBpm", "gridOrigin", "cueBank", "publishCalls")

            def spare_snapshot():
                return {booth.name: {key: spare(booth)[key] for key in spare_fields} for booth in booths}

            checks["librarySupersedesFirstFile"] = spare_snapshot()
            guest.batch(
                dict(t="library-resolve", root=root, map={"4": dict(contentId="missing-selection",
                     preparation=dict(prepared("Missing selection", 128), audio=str(out / "missing.wav")))}),
                dict(t="library-load", deck=1, root=root, id=4, contentId="missing-selection"),
            )
            wait_for(lambda: spare(guest)["metadata"].startswith("Load failed") and
                     spare(guest)["metadataTooltip"] == "Library audio file is no longer available",
                     "missing shared library audio reported on the deck", seconds=3)
            assert spare_snapshot() == checks["librarySupersedesFirstFile"]
            assert snapshot() == library_replacement and playback(False)
            checks["missingSharedLibraryAudioKeepsDeck"] = spare_snapshot()

            guest.command(t="load", deck=0, source=str(exit_candidate))
            wait_for(lambda: "Preparing replacement" in guest.report()["message"], "leave candidate staged")
            guest.command(t="leave-room")
            wait_for(lambda: guest.report()["session"]["phase"] == "offline" and
                     not guest.report()["session"]["networkWorkerRunning"], "leave cancels staged replacement")
            assert snapshot() == library_replacement and playback(False)
            checks["leaveRetainsLoadedDeck"] = snapshot()
            for booth in booths:
                assert booth.process.wait(timeout=38) == 0
                final = booth.report()
                assert not final["errors"] and final["status"] == "CAPTURED"
                assert deck(booth)["identity"] == library_id
            result.update(status="PASS", transport=expected_path,
                          programme={booth.name: programme_evidence(booth, first[booth.name], last[booth.name])
                                     for booth in booths})
        except Exception as error:
            result.update(status="FAIL", error=repr(error))
            raise
        finally:
            for booth in booths:
                if booth.process.poll() is None:
                    booth.process.terminate()
                    booth.process.wait(timeout=5)
            service.stdin.close()
            service.wait(timeout=8)
            (out / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps({"status": result["status"], "checks": list(checks)}, indent=2))


if __name__ == "__main__":
    main()
