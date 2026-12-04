"""Keep a live relay connection open but silent, then verify automatic rejoin."""

import argparse
import hashlib
import importlib
import json
from pathlib import Path
import subprocess
import time

probe = importlib.import_module("mixed-analysis-playback-acceptance")
prepared = importlib.import_module("shared-track-replacement-acceptance").prepared


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    args = parser.parse_args()
    exe, out = args.exe.resolve(strict=True), args.out.resolve()
    out.mkdir(parents=True)
    track = probe.make_track(out / "track.wav", 24000, 50, 220)
    track_id = hashlib.sha256(track.read_bytes()).hexdigest()
    booths = []
    result = {"status": "FAIL"}
    wait = probe.wait_for

    def deck(report):
        return report["decks"][0]

    with (out / "service.log").open("w", encoding="utf-8") as log:
        service = subprocess.Popen(
            [str(exe.with_name("node.exe")), str(Path(__file__).with_name("room-signal-stall-service.mjs").resolve())],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log, creationflags=subprocess.CREATE_NO_WINDOW,
        )
        try:
            urls = json.loads(service.stdout.readline())
            room = None
            for name, endpoint in (("a", urls["host"]), ("b", urls["guest"])):
                booth = probe.Booth(name, out, exe, endpoint, room, False, False)
                booths.append(booth)
                report = wait(lambda: (r if (r := booth.report())["recording"] and
                                          r["session"]["phase"] == "joined" else None), "room joined")
                assert report["sourceSoftware"] and not report["audioDeviceOpened"]
                room = report["session"]["room"]
            host, guest = booths
            wait(lambda: guest.report()["session"]["clockSynced"], "initial session clock")
            host.command(t="load", deck=0, source=str(track), preparation=prepared("Stalled signal fixture", 120))
            wait(lambda: all(deck(booth.report())["ready"] and deck(booth.report())["identity"] == track_id
                             for booth in booths), "both decks loaded")
            host.command(t="ui-control", path="ch0.fader", value=.7)
            host.command(t="play", deck=0, position=5.)
            wait(lambda: all(deck(booth.report())["nativePlaying"] for booth in booths), "both decks playing")
            time.sleep(.35)
            before = guest.report()
            start = before["recordingReport"]["acceptedFrames"]
            start_time = time.monotonic()
            service.stdin.write(b"stall\n")
            service.stdin.flush()
            result["stalledStreams"] = json.loads(service.stdout.readline())["stalled"]
            assert result["stalledStreams"] >= 2

            recovering = wait(lambda: (r if (r := guest.report())["session"]["phase"] == "reconnecting" else None),
                              "client detects stalled signaling", seconds=12)
            result["detectedSeconds"] = time.monotonic() - start_time
            result["before"] = before["session"]["phase"]
            result["during"] = recovering["session"]["phase"]
            assert recovering["recording"] and deck(recovering)["nativePlaying"]
            after = wait(lambda: (r if (r := guest.report())["session"]["phase"] == "joined" and
                                     r["session"]["compatiblePeers"] == 1 else None), "guest repairs the same room")
            result["rejoinedSeconds"] = time.monotonic() - start_time
            assert after["session"]["room"] == room
            assert after["session"]["peer"] == before["session"]["peer"]
            assert after["session"]["networkProcessId"] == before["session"]["networkProcessId"]
            assert deck(after)["nativeTrackId"] == deck(recovering)["nativeTrackId"] == deck(before)["nativeTrackId"]
            assert deck(after)["nativePlaying"] and deck(after)["cueBank"] == deck(before)["cueBank"]
            assert host.report()["session"]["phase"] == "joined"
            time.sleep(.4)
            offsets = []
            for _ in range(6):
                a, b = deck(host.report()), deck(guest.report())
                assert a["nativePlaying"] and b["nativePlaying"]
                common = max(a["sessionAtPosition"], b["sessionAtPosition"])
                first = a["position"] + (common - a["sessionAtPosition"]) * a["rate"] / 1000
                second = b["position"] + (common - b["sessionAtPosition"]) * b["rate"] / 1000
                offsets.append(abs(first - second) * 1000)
                time.sleep(.08)
            result["maximumPostRejoinDifferenceMs"] = max(offsets)
            assert max(offsets) < 25, offsets
            end = guest.report()["recordingReport"]["acceptedFrames"]

            for booth in booths:
                assert booth.process.wait(timeout=38) == 0
                report = booth.report()
                assert report["status"] == "CAPTURED" and not report["errors"], report["errors"]
            result.update(status="PASS", after=after["session"]["phase"],
                          programme=probe.programme_evidence(guest, start, end))
        except Exception as error:
            result["error"] = repr(error)
            raise
        finally:
            for booth in booths:
                if booth.process.poll() is None:
                    booth.process.terminate()
                    booth.process.wait(timeout=5)
            service.stdin.close()
            service.wait(timeout=8)
            (out / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
