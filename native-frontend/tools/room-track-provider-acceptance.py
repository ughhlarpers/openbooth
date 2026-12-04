"""A late joiner recovers an exact track from the surviving booth that has it."""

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
    parser.add_argument("--direct", action="store_true")
    args = parser.parse_args()
    out, exe = args.out.resolve(), args.exe.resolve(strict=True)
    out.mkdir(parents=True)
    source = probes.make_track(out / "source.wav", 24000, 25, 330)
    prepared = dict(title="Provider test", prepared=True, bpm=123.0, firstBeatSec=.25, key="6A",
                    variable=False, beats=[], hotCues=[dict(hotCue=1, timeSec=2., comment="Shared cue")],
                    threeBand="Hjxa" * 800)
    booths = []
    result = {"status": "FAIL"}
    with (out / "service.log").open("w", encoding="utf-8") as log:
        service = subprocess.Popen([str(exe.with_name("node.exe")),
                                    str(Path(__file__).with_name("room-test-service.mjs").resolve()),
                                    "--four-dj"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                   stderr=log, creationflags=subprocess.CREATE_NO_WINDOW)
        try:
            url = json.loads(service.stdout.readline())["url"]

            def launch(name, code=None, *, shared_tracks=True):
                booth = probes.Booth(name, out, exe, url, code, args.direct, False,
                                     shared_tracks=shared_tracks)
                booths.append(booth)
                probes.wait_for(lambda: booth.report()["session"]["phase"] == "joined", name + " join")
                return booth

            def deck(booth):
                return booth.report()["decks"][0]

            origin = launch("a")
            code = origin.report()["session"]["room"]
            holder = launch("c", code)
            probes.wait_for(lambda: all(booth.report()["session"]["compatiblePeers"] == 1
                                       for booth in (origin, holder)), "origin and holder compatible")
            origin.command(t="load", deck=0, source=str(source), preparation=prepared)
            probes.wait_for(lambda: deck(holder)["ready"] and deck(holder)["sharedAnalysis"], "holder received track")
            original = deck(holder)
            # The additional compatible booth keeps control snapshots but does
            # not subscribe to track audio. Its ID sorts before the holder.
            empty = launch("b", code, shared_tracks=False)
            probes.wait_for(lambda: all(booth.report()["session"]["compatiblePeers"] == 2
                                       for booth in (origin, holder, empty)), "three compatible booths")
            origin.command(t="disconnect")
            probes.wait_for(lambda: all(booth.report()["session"]["compatiblePeers"] == 1
                                       for booth in (holder, empty)), "origin departed")
            guest = launch("d", code)
            probes.wait_for(lambda: guest.report()["session"]["compatiblePeers"] == 2, "guest sees both survivors")
            probes.wait_for(lambda: deck(guest)["ready"] and deck(guest)["identity"] == original["identity"],
                            "guest recovers audio from the surviving holder", seconds=8)
            acquired = deck(guest)
            assert acquired["sharedAnalysis"] and not acquired["analysisWorker"]
            assert acquired["analysisHash"] == original["analysisHash"]
            assert acquired["gridBpm"] == 123.0 and acquired["cueBank"][0]["comment"] == "Shared cue"
            snapshot = guest.report()
            assert snapshot["sourceSoftware"] and not snapshot["audioDeviceOpened"]
            assert snapshot["session"]["transportPath"] == ("direct" if args.direct else "relay")
            events = snapshot["transferEvents"]
            received = next(event for event in events if event["t"] == "track-ready" and
                            event["identity"] == acquired["identity"])
            assert received["from"] == "cccc" and not received["cached"]
            result.update(status="PASS", audioIdentity=acquired["identity"], analysisHash=acquired["analysisHash"],
                          lookupHint="bbbb", downloadedFrom=received["from"], transferMs=received["elapsedMs"],
                          transport=guest.report()["session"]["transportPath"],
                          audioDeviceOpened=guest.report()["audioDeviceOpened"])
        except Exception as error:
            result["error"] = str(error)
            raise
        finally:
            for booth in booths:
                if booth.process.poll() is None:
                    booth.process.terminate()
                booth.process.wait(timeout=5)
            service.stdin.close()
            service.wait(timeout=5)
            (out / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
