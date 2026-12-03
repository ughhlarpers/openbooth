"""Verify room guidance for an observed incompatible peer and a recovered handshake."""

import argparse
import importlib
import json
from pathlib import Path
import subprocess
import time

probe = importlib.import_module("mixed-analysis-playback-acceptance")
prepared = importlib.import_module("shared-track-replacement-acceptance").prepared

GUEST = """
import {createInterface} from 'node:readline';
import {pathToFileURL} from 'node:url';
const [module, service, code, peer] = process.argv.slice(2);
const {RoomClient} = await import(pathToFileURL(module).href);
const client = new RoomClient(() => {}, {direct:false});
await client.start({service, code, peer, name:'Fixture guest', mode:'join', direct:false});
const input = createInterface({input:process.stdin});
for await (const line of input) {
    client.relay('aaaa', {
        t:'native-hello', version:1, ack:true, sharedJogMode:true, sharedCrossfader:true,
        capability:line === 'compatible' ? 'mixer-clock-decks-cues-loops-jog-mt-fx-color-grid-syncui-18' : 'fixture-other-version'
    });
}
client.stop(true);
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    args = parser.parse_args()
    exe, out = args.exe.resolve(strict=True), args.out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    script = out / "guest.mjs"
    script.write_text(GUEST, encoding="utf-8")
    node = exe.with_name("node.exe")
    track = probe.make_track(out / "track.wav", 24000, 20, 220)
    booth = guest = None
    result = {"status": "FAIL"}

    def snapshot(test, label):
        def check():
            report = booth.report()
            return report if test(report) else None
        return probe.wait_for(check, label, seconds=4)

    with (out / "service.log").open("w", encoding="utf-8") as log:
        service = subprocess.Popen(
            [str(node), str(Path(__file__).with_name("room-test-service.mjs"))],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log,
            creationflags=subprocess.CREATE_NO_WINDOW,
        )
        try:
            url = json.loads(service.stdout.readline())["url"]
            booth = probe.Booth("a", out, exe, url, None, False, False)
            initial = snapshot(lambda r: r["session"]["phase"] == "joined" and r["recording"], "host joined")
            assert not initial["audioDeviceOpened"] and initial["sourceSoftware"]
            booth.command(t="load", deck=0, source=str(track), preparation=prepared("Compatibility fixture", 120))
            snapshot(lambda r: r["decks"][0]["ready"], "track ready")
            booth.command(t="play", deck=0, position=2.)
            playing = snapshot(lambda r: r["decks"][0]["nativePlaying"], "deck playing")
            start_frames = playing["recordingReport"]["acceptedFrames"] + 24000
            before = snapshot(lambda r: r["recordingReport"]["acceptedFrames"] >= start_frames, "programme established")
            start_frames = before["recordingReport"]["acceptedFrames"]

            for peer, recover in (("bbbb", True), ("cccc", False)):
                guest = subprocess.Popen(
                    [str(node), str(script), str(exe.parent / "Network/room-client.mjs"), url,
                     initial["session"]["room"], peer],
                    stdin=subprocess.PIPE, stderr=log, creationflags=subprocess.CREATE_NO_WINDOW,
                )
                snapshot(lambda r: r["session"]["peers"] == 1, "guest joined")
                guest.stdin.write(b"incompatible\n")
                guest.stdin.flush()
                # Open the panel after the mismatched hello on the first visit.
                time.sleep(.2)
                booth.command(t="room-ui")
                mismatch = snapshot(
                    lambda r: "Incompatible DJ build" in (r["roomPanel"] or {}).get("connection", ""),
                    "visible matching-version guidance")
                result[f"mismatch{peer}"] = mismatch["roomPanel"]
                assert mismatch["roomPanel"]["toolbar"] == "Room | Version mismatch"
                assert mismatch["session"]["compatiblePeers"] == 0 and mismatch["decks"][0]["nativePlaying"]
                if recover:
                    guest.stdin.write(b"compatible\n")
                    guest.stdin.flush()
                    result["recovered"] = snapshot(
                        lambda r: r["session"]["compatiblePeers"] == 1 and
                        r["roomPanel"]["connection"] == "Hosting / Application relay", "compatible hello recovery")["roomPanel"]
                guest.stdin.close()
                assert guest.wait(timeout=6) == 0
                guest = None
                result[f"departed{peer}"] = snapshot(
                    lambda r: r["session"]["peers"] == 0 and
                    r["roomPanel"]["connection"] == "Hosting / Application relay", "guest departure cleared guidance")["roomPanel"]
                assert result[f"departed{peer}"]["toolbar"] == f"Room {initial['session']['room']}"

            after = snapshot(
                lambda r: r["decks"][0]["nativePlaying"] and
                r["recordingReport"]["acceptedFrames"] >= start_frames + 48000, "host still playing")
            assert before["decks"][0]["nativeTrackId"] == after["decks"][0]["nativeTrackId"]
            booth.command(t="finish-probe")
            assert booth.process.wait(timeout=8) == 0
            assert booth.report()["status"] == "CAPTURED"
            result["programme"] = probe.programme_evidence(
                booth, start_frames, after["recordingReport"]["acceptedFrames"])
            result["status"] = "PASS"
        except Exception as error:
            result["error"] = str(error)
            raise
        finally:
            for process in (None if booth is None else booth.process, guest):
                if process is not None and process.poll() is None:
                    process.terminate()
                    process.wait(timeout=5)
            service.stdin.close()
            service.wait(timeout=8)
            (out / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
