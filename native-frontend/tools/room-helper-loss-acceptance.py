"""Exercise loss of the owned local room helper during source-engine playback."""

import argparse
import importlib
import json
import os
from pathlib import Path
import signal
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
    original = probe.make_track(out / "track.wav", 24000, 45, 220)
    booths = []
    evidence = {"status": "FAIL"}

    def read(booth):
        row = booth.report()
        assert row["sourceSoftware"] and not row["audioDeviceOpened"]
        return row

    with (out / "service.log").open("w", encoding="utf-8") as log:
        service = subprocess.Popen(
            [str(exe.with_name("node.exe")), str(Path(__file__).with_name("room-test-service.mjs").resolve())],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log, creationflags=subprocess.CREATE_NO_WINDOW,
        )
        try:
            url = json.loads(service.stdout.readline())["url"]
            room = None
            for name in ("a", "b"):
                booth = probe.Booth(name, out, exe, url, room, False, False)
                booths.append(booth)
                ready = probe.wait_for(lambda: (r if (r := read(booth))["recording"] and
                                                 r["session"]["phase"] == "joined" else None), "joined")
                room = ready["session"]["room"]
            host, guest = booths
            probe.wait_for(lambda: read(guest)["session"]["clockSynced"], "guest clock aligned")
            host.command(t="load", deck=0, source=str(original), preparation=prepared("Continuity", 120))
            probe.wait_for(lambda: all(read(booth)["decks"][0]["ready"] for booth in booths), "track ready")
            host.command(t="ui-control", path="ch0.fader", value=.7)
            host.command(t="play", deck=0, position=5.)
            probe.wait_for(lambda: all(read(booth)["decks"][0]["nativePlaying"] for booth in booths), "playing")
            guest.command(t="monitor", field="cue", deck=0, on=True)
            guest.command(t="room-ui", action="show")
            probe.wait_for(lambda: (r := read(guest))["roomPanel"] is not None and r["privateCue"][0],
                           "room panel and guest private cue")
            time.sleep(.35)

            before = read(guest)
            helper = before["session"]["networkProcessId"]
            assert helper > 0 and helper not in {service.pid, host.process.pid, guest.process.pid,
                                                read(host)["session"]["networkProcessId"]}
            assert guest.process.poll() is None and before["session"]["networkWorkerRunning"]
            evidence["before"] = before
            start_frame = before["recordingReport"]["acceptedFrames"]
            os.kill(helper, signal.SIGTERM)
            stopped = probe.wait_for(
                lambda: (r if not (r := read(guest))["session"]["networkWorkerRunning"] and
                         any(error.startswith("Room helper") for error in r["errors"]) else None),
                "owned helper failure reported",
            )
            evidence["stopped"] = stopped
            assert stopped["session"]["phase"] == "failed", stopped["session"]["phase"]
            assert stopped["session"]["transportPath"] == "offline"
            assert stopped["roomPanel"]["connection"].startswith("Connection failed")
            assert stopped["roomPanel"]["leaveEnabled"] and not stopped["roomPanel"]["hostEnabled"]
            assert stopped["decks"][0]["nativePlaying"] and stopped["recording"]
            assert stopped["decks"][0]["nativeTrackId"] == before["decks"][0]["nativeTrackId"]

            guest.command(t="room-ui", action="leave")
            solo = probe.wait_for(lambda: (r if (r := read(guest))["session"]["phase"] == "offline" else None),
                                  "Back to Solo")
            evidence["solo"] = solo
            assert solo["roomPanel"]["hostEnabled"] and solo["recording"] and solo["decks"][0]["nativePlaying"]
            assert solo["decks"][0]["nativeTrackId"] == before["decks"][0]["nativeTrackId"]
            assert solo["decks"][0]["cueBank"] == before["decks"][0]["cueBank"]
            assert solo["privateCue"] == before["privateCue"]
            time.sleep(1.2)
            end_frame = read(guest)["recordingReport"]["acceptedFrames"]
            assert read(host)["session"]["phase"] == "joined" and read(host)["decks"][0]["nativePlaying"]
            guest.command(t="play", deck=0)
            probe.wait_for(lambda: not read(guest)["decks"][0]["nativePlaying"], "pause before rehost")
            guest.command(t="room-ui", action="host", config={"service": url, "name": "Recovered", "code": ""})
            rehosted = probe.wait_for(lambda: (r if (r := read(guest))["session"]["phase"] == "joined" and
                                                 r["session"]["room"] != room else None), "new room")
            assert rehosted["session"]["networkProcessId"] != helper and rehosted["recording"]
            for booth in booths:
                assert booth.process.wait(timeout=38) == 0
                assert booth.report()["status"] == "CAPTURED"
            errors = read(guest)["errors"]
            assert len(errors) == 1 and errors[0].startswith("Room helper"), errors
            assert not read(host)["errors"]
            evidence.update(status="PASS", newRoom=rehosted["session"]["room"],
                            programme=probe.programme_evidence(guest, start_frame, end_frame))
        except Exception as error:
            evidence["error"] = repr(error)
            raise
        finally:
            for booth in booths:
                if booth.process.poll() is None:
                    booth.process.terminate()
                    booth.process.wait(timeout=5)
            service.stdin.close()
            service.wait(timeout=8)
            (out / "result.json").write_text(json.dumps(evidence, indent=2), encoding="utf-8")
    print(json.dumps({"status": evidence["status"], "programme": evidence["programme"]}, indent=2))


if __name__ == "__main__":
    main()
