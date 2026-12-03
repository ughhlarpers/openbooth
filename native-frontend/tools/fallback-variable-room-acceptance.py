"""Verify a generated tempo step reaches two native booths as one beat map."""
import argparse
import importlib
import json
import math
from pathlib import Path
import subprocess

probe = importlib.import_module("mixed-analysis-playback-acceptance")
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--exe", required=True, type=Path)
parser.add_argument("--track", required=True, type=Path, help="120-to-128 BPM fixture from the native cache test")
parser.add_argument("--out", required=True, type=Path)
args = parser.parse_args()
exe = args.exe.resolve(strict=True)
track = args.track.resolve(strict=True)
out = args.out.resolve()
out.mkdir(parents=True)

booths = []
result = {"status": "FAIL"}
with (out / "service.log").open("w") as log:
    service = subprocess.Popen(
        [str(exe.with_name("node.exe")), str(Path(__file__).with_name("room-test-service.mjs"))],
        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log, creationflags=subprocess.CREATE_NO_WINDOW,
    )
    try:
        url = json.loads(service.stdout.readline())["url"]
        room = None
        for name in ("a", "b"):
            booth = probe.Booth(name, out, exe, url, room, True, False)
            booths.append(booth)
            ready = probe.wait_for(lambda: (r if (r := booth.report())["recording"] and
                                             r["session"]["phase"] == "joined" else None), "joined")
            assert ready["sourceSoftware"] and not ready["audioDeviceOpened"]
            room = ready["session"]["room"]
        host, guest = booths

        def deck(booth):
            return booth.report()["decks"][0]

        def both(predicate):
            return all(predicate(booth.report()) for booth in booths)

        probe.wait_for(lambda: both(lambda r: r["session"]["transportPath"] == "direct"
                                     and r["session"]["clockSynced"]), "direct room and clock")
        host.command(t="load", deck=0, source=str(track))
        probe.wait_for(lambda: all(deck(booth)["ready"] for booth in booths), "native loads", seconds=15)
        original = [deck(booth) for booth in booths]
        for row in original:
            assert row["gridVariable"] and row["gridBeatCount"] > 190 and row["waveBytes"] > 0, row
            assert abs(row["gridBpm"] - 120) < .15, row
        for field in ("gridBeatCount", "gridFirstBeat", "gridLastBeat", "analysisHash"):
            assert original[0][field] == original[1][field], field
        assert original[0]["analysisWorker"] and original[1]["sharedAnalysis"] and not original[1]["analysisWorker"]

        host.command(t="ui-control", path="ch0.fader", value=.8)
        host.command(t="seek", deck=0, position=42.5)
        probe.wait_for(lambda: all(abs(deck(booth)["position"] - 42.5) < .08 for booth in booths), "paused seek")
        host.command(t="play", deck=0)

        def bpm_at(tempo):
            def matching():
                rows = [booth.report() for booth in booths]
                if all(row["decks"][0]["nativePlaying"] and row["fxGrid"]
                       and abs(60 * row["fxGrid"]["bps"] - tempo) < .2 for row in rows):
                    return [row["fxGrid"] for row in rows]
                return None
            return probe.wait_for(matching, f"both booths at {tempo} BPM", seconds=6)

        before_tempo = bpm_at(120)
        start = [booth.report()["recordingReport"]["acceptedFrames"] for booth in booths]
        after_tempo = bpm_at(128)
        guest.command(t="grid-input", deck=0, action="later")
        probe.wait_for(lambda: all(deck(booth)["gridOrigin"] > original[0]["gridOrigin"]+.0001
                                   and deck(booth)["nativePlaying"] for booth in booths), "live grid edit converges")
        edited = [deck(booth) for booth in booths]
        assert edited[0]["gridOrigin"] == edited[1]["gridOrigin"]
        assert all(old["nativeTrackId"] == new["nativeTrackId"]
                   and old["gridBeatCount"] == new["gridBeatCount"] and new["gridVariable"]
                   and old["analysisHash"] == new["analysisHash"] for old, new in zip(original, edited))
        end = [booth.report()["recordingReport"]["acceptedFrames"] for booth in booths]
        host.command(t="play", deck=0)
        probe.wait_for(lambda: all(not deck(booth)["nativePlaying"] for booth in booths), "paused before tail checks")
        host.command(t="quantize", deck=0, on=False)
        probe.wait_for(lambda: both(lambda r: r["decks"][0]["quantization"] > 6), "unquantized tail controls")

        def seek_tail(position):
            host.command(t="seek", deck=0, position=position)
            probe.wait_for(lambda: all(abs(deck(booth)["position"] - position) < .03 for booth in booths),
                           "shared paused tail seek")

        def rejected_tail_command(**message):
            before = [deck(booth)["loop"] for booth in booths]
            guest.command(deck=0, **message)
            probe.wait_for(lambda: guest.report()["commandId"] == len(guest.commands)
                           and "past the end of the track" in guest.report()["message"], "tail loop rejected")
            assert all(deck(booth)["loop"] == state for booth, state in zip(booths,before)), before

        seek_tail(99.0)
        rejected_tail_command(t="auto-loop")
        seek_tail(97.75)
        guest.command(t="auto-loop", deck=0)
        probe.wait_for(lambda: all(deck(booth)["loop"]["active"] for booth in booths), "shared full-length loop")
        valid = [deck(booth)["loop"] for booth in booths]
        assert valid[0] == valid[1] and abs(valid[0]["end"] - 99.625) < .02 and valid[0]["beats"] == 4, valid
        rejected_tail_command(t="loop-resize", factor=2)

        guest.command(t="auto-loop", deck=0)
        probe.wait_for(lambda: all(not deck(booth)["loop"]["active"] for booth in booths), "exit tail loop")
        analysis = next(e for e in guest.report()["transferEvents"] if e["t"] == "track-ready"
                        and e["analysisHash"] == original[1]["analysisHash"])
        beats = json.loads(Path(analysis["analysis"]).read_text(encoding="utf-8"))["beats"]
        interval_start, interval_end = beats[130:132]
        assert abs(60 / (interval_end - interval_start) - 128) < .2
        interval_start += edited[1]["gridOrigin"] - original[1]["gridOrigin"]
        period = beats[131] - beats[130]
        playhead = interval_start + period * .10
        host.command(t="seek", deck=0, position=playhead)
        probe.wait_for(lambda: all(abs(deck(booth)["position"] - playhead) < .002 for booth in booths),
                       "seek between the sixteenth and eighth subdivisions")
        host.command(t="quantize", deck=0, on=True)
        probe.wait_for(lambda: all(deck(booth)["quantization"] <= 6 for booth in booths), "enable quantization")
        guest.command(t="midi-button", target="d0@cdj-3000x:screen/loop=0.0625")
        probe.wait_for(lambda: all(deck(booth)["loop"]["active"] for booth in booths), "shared fixed sixteenth")
        sixteenths = [deck(booth)["loop"] for booth in booths]
        assert sixteenths[0] == sixteenths[1] and sixteenths[0]["beats"] == 1/16, sixteenths
        assert abs(sixteenths[0]["start"] - (interval_start + period/16)) < .00001, sixteenths
        assert abs(sixteenths[0]["end"] - (interval_start + period/8)) < .00001, sixteenths
        for booth in booths:
            booth.command(t="finish-probe")
        programme = {}
        for i, booth in enumerate(booths):
            assert booth.process.wait(timeout=10) == 0 and booth.report()["status"] == "CAPTURED"
            report = booth.report()
            assert not report["errors"] and report["nativeServoDropped"] == 0
            recording = report["recordingReport"]
            pcm = probe.pcm_chunk(out / f"{booth.name}.wav")
            assert recording["status"] == "PASS" and recording["droppedFrames"] == 0
            assert len(pcm)//2 == recording["acceptedFrames"] == recording["writtenFrames"]
            frames=pcm[start[i]*2:end[i]*2]
            assert frames and all(math.isfinite(value) for value in frames)
            level=math.sqrt(sum(value*value for value in frames)/len(frames))
            assert level > .005, level
            programme[booth.name] = {"rms":level,"frames":len(pcm)//2,"droppedFrames":0}
        result.update(status="PASS", beatCount=original[0]["gridBeatCount"], guestReusedMetadata=True,
                      direct=True, beforeTempo=before_tempo, afterTempo=after_tempo,
                      liveEditWithoutReload=True, sharedFullLengthLoop=valid[0],
                      rejectedShortenedStartAndResize=True, sharedQuantizedSixteenth=sixteenths[0],
                      programme=programme, audioDeviceOpened=False)
    finally:
        for booth in booths:
            if booth.process.poll() is None:
                booth.process.kill()
                booth.process.wait(timeout=5)
        service.stdin.close()
        service.wait(timeout=8)
        (out / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
print(json.dumps(result, indent=2))
