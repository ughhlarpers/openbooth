"""Exercise PLAY after local audio stop with a held CUE or queued room launch."""

import argparse
import importlib
import json
from pathlib import Path
import subprocess

probes = importlib.import_module("mixed-analysis-playback-acceptance")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--mode", choices=("solo", "shared"), required=True)
    args = parser.parse_args()
    out, exe = args.out.resolve(), args.exe.resolve(strict=True)
    out.mkdir(parents=True)
    source = probes.make_track(out / "track.wav", 24000, 25, 330)
    prepared = dict(title="Output restart", prepared=True, bpm=123.0, firstBeatSec=.25, key="6A",
                    variable=False, beats=[], hotCues=[], threeBand="Hjxa" * 800)
    booths, stages = [], {}
    result = {"status": "FAIL", "mode": args.mode, "stages": stages}
    with (out / "service.log").open("w", encoding="utf-8") as log:
        service = subprocess.Popen([str(exe.with_name("node.exe")),
                                    str(Path(__file__).with_name("room-test-service.mjs").resolve())],
                                   stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log,
                                   creationflags=subprocess.CREATE_NO_WINDOW)
        try:
            url = json.loads(service.stdout.readline())["url"]

            def launch(name, room=None):
                booth = probes.Booth(name, out, exe, url, room, False, False,
                                     offline_solo=args.mode == "solo")
                booths.append(booth)
                probes.wait_for(lambda: booth.report()["audioReady"], name + " software output")
                return booth

            def deck(booth):
                return booth.report()["decks"][0]

            def acknowledge(booth):
                probes.wait_for(lambda: booth.report()["commandId"] == len(booth.commands),
                                booth.name + " command acknowledgement")

            a = launch("a")
            b = None
            if args.mode == "shared":
                code = probes.wait_for(lambda: a.report()["session"]["room"], "host room code")
                b = launch("b", code)
                probes.wait_for(lambda: all(booth.report()["session"]["clockSettled"] and
                                           booth.report()["session"]["compatiblePeers"] == 1 for booth in booths),
                                "shared clock ready")
            a.command(t="load", deck=0, source=str(source), preparation=prepared)
            probes.wait_for(lambda: all(deck(booth)["ready"] for booth in booths), "track buffered")
            listener = b or a

            if b is None:
                a.command(t="cue-button", deck=0, held=True)
                probes.wait_for(lambda: deck(a)["cueHeld"] and deck(a)["nativePlaying"], "held cue audition")
                a.command(t="audio-stop")
                acknowledge(a)
                stages["stopped"] = deck(a)
                a.command(t="play", deck=0)
                acknowledge(a)
                stages["firstPlay"] = deck(a)
                probes.wait_for(lambda: a.report()["audioReady"] and deck(a)["nativePlaying"],
                                "first PLAY reopens audio", seconds=4)
                a.command(t="cue-button", deck=0, held=False)
                acknowledge(a)
                assert not deck(a)["cueHeld"] and deck(a)["nativePlaying"]
                stages["lateRelease"] = deck(a)
            else:
                at = a.report()["session"]["sessionNow"] + 5000.
                event = dict(deck=0, at=at, pos=2., rate=1., playing=True, launch=False,
                             seamless=False, ramp=False, slide=0)
                a.command(t="sync-plan", deck=0, plan=[event])
                probes.wait_for(lambda: deck(b)["queuedStart"] and not deck(b)["nativePlaying"], "room launch queued")
                before = a.report()["session"]["deckFacts"]
                b.command(t="audio-stop")
                acknowledge(b)
                stages["stopped"] = deck(b)
                assert not b.report()["audioReady"] and deck(b)["queuedStart"]
                b.command(t="play", deck=0)
                acknowledge(b)
                stages["firstPlay"] = deck(b)
                probes.wait_for(lambda: b.report()["audioReady"] and deck(b)["ready"],
                                "first PLAY reopens audio for the room queue", seconds=3)
                early = b.report()
                assert not early["decks"][0]["nativePlaying"] and early["session"]["sessionNow"] < at
                stages["early"] = early["decks"][0]
                probes.wait_for(lambda: all(deck(booth)["nativePlaying"] for booth in booths),
                                "both booths play at the room deadline")
                assert all(booth.report()["session"]["deckFacts"] == before for booth in booths)
                stages["roomLaunch"] = deck(b)

            assert all(booth.report()["sourceSoftware"] and not booth.report()["audioDeviceOpened"]
                       for booth in booths)
            assert listener.report()["audioReady"]
            result["status"] = "PASS"
        except Exception as error:
            result["error"] = str(error)
            raise
        finally:
            for booth in booths:
                if booth.process.poll() is None:
                    try:
                        booth.command(t="finish-probe")
                        booth.process.wait(timeout=5)
                    except (subprocess.TimeoutExpired, OSError, AssertionError):
                        booth.process.terminate()
                        booth.process.wait(timeout=5)
            service.stdin.close()
            service.wait(timeout=5)
            (out / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
