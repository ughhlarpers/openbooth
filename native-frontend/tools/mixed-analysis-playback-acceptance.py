"""Monitor uninterrupted programme during a remote, unprepared track load."""

import argparse
import array
import base64
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import time
import wave


def make_track(path, rate, seconds, frequency):
    # Repeat a half-second beat with a continuous pilot tone on each channel.
    period = array.array("h")
    for frame in range(rate // 2):
        t = frame / rate
        kick = .4 * math.exp(-35 * t) * math.sin(math.tau * 100 * t)
        period.extend(int(22000 * (kick + .12 * math.sin(math.tau * f * t)))
                      for f in (frequency, frequency + 220))
    with wave.open(str(path), "wb") as output:
        output.setparams((2, 2, rate, 0, "NONE", "not compressed"))
        for _ in range(seconds * 2):
            output.writeframesraw(period.tobytes())
    return path


def percentile(values, fraction):
    values = sorted(values)
    return values[int((len(values) - 1) * fraction)]


class Booth:
    def __init__(self, name, out, exe, url, room, direct, reduced_waveforms, *,
                 shared_tracks=True, offline_solo=False, decoded_audio_budget=None):
        self.name = name
        self.out = out
        self.commands = []
        config = out / f"{name}.config.json"
        settings=dict(
            service=url, mode="join" if room else "host", code=room, peer=name * 4,
            name=name, durationMs=35000, sharedTracks=shared_tracks, sourceSoftware=True,
            sourceDirect=direct, offlineSolo=offline_solo)
        if decoded_audio_budget is not None:
            settings["decodedAudioBudget"]=decoded_audio_budget
        config.write_text(json.dumps(settings), encoding="utf-8")
        profile = out / f"{name}-profile"
        if reduced_waveforms:
            preference = profile / "SyzygyNativePreview" / "waveform-display-v1.json"
            preference.parent.mkdir(parents=True, exist_ok=True)
            preference.write_text(json.dumps(dict(reducedMovingDetail=True)), encoding="utf-8")
        self.process = subprocess.Popen(
            [str(exe), "--shared-mixer-probe", str(config), str(out / f"{name}.json")],
            env={**os.environ, "SYZYGY_NATIVE_PREVIEW_HOME": str(profile)},
            creationflags=subprocess.CREATE_NO_WINDOW)

    def report(self):
        path = self.out / f"{self.name}.json"
        return wait_for(lambda: json.loads(path.read_text(encoding="utf-8")),
                        f"{self.name} probe report", seconds=2)

    def command(self, **action):
        self.batch(action)

    def batch(self, *actions):
        for action in actions:
            self.commands.append(dict(id=len(self.commands) + 1, command=action))
        path = self.out / f"{self.name}.commands.json"
        temp = path.with_suffix(".tmp")
        temp.write_text(json.dumps(self.commands), encoding="utf-8")
        wait_for(lambda: os.replace(temp, path) is None, "publish probe command", seconds=2)


def wait_for(check, label, seconds=10):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        try:
            value = check()
            if value:
                return value
        except (FileNotFoundError, PermissionError, json.JSONDecodeError):
            pass
        time.sleep(.025)
    raise AssertionError(f"Timed out: {label}")


def pcm_chunk(path):
    with path.open("rb") as source:
        assert source.read(4) == b"RIFF"
        source.read(4)
        assert source.read(4) == b"WAVE"
        format_seen = False
        while header := source.read(8):
            key, size = struct.unpack("<4sI", header)
            if key == b"fmt ":
                fmt = source.read(size)
                codec, channels, rate, _, stride, bits = struct.unpack_from("<HHIIHH", fmt)
                assert (channels, rate, stride, bits) == (2, 48000, 8, 32)
                assert codec == 3 or (codec == 0xfffe and fmt[24:26] == b"\x03\0")
                format_seen = True
            elif key == b"data":
                assert format_seen and size % 8 == 0, "Invalid programme WAV frame alignment"
                pcm = array.array("f")
                pcm.fromfile(source, size // 4)
                return pcm
            else:
                source.seek(size, os.SEEK_CUR)
            source.seek(size % 2, os.SEEK_CUR)
    raise AssertionError("Missing programme audio")


def finalized_programme(booth):
    report = booth.report()["recordingReport"]
    assert report["status"] == "PASS" and report["droppedFrames"] == 0, report
    pcm = pcm_chunk(booth.out / f"{booth.name}.wav")
    assert len(pcm) // 2 == report["writtenFrames"] == report["acceptedFrames"] > 0, report
    assert all(math.isfinite(value) for value in pcm)
    return pcm, report


def programme_evidence(booth, start, end):
    pcm, report = finalized_programme(booth)
    assert 0 < start < end <= len(pcm) // 2 and end - start >= 48000
    block = 960  # Stereo, 10 ms.
    block_peaks = [max(map(abs, pcm[at:at + block]))
                   for at in range(start * 2, end * 2 - block + 1, block)]
    minimum_peak = min(block_peaks)
    assert math.isfinite(minimum_peak) and minimum_peak > .001, (booth.name, minimum_peak)
    return dict(recordedFrames=len(pcm) // 2, inspectedBlocks=len(block_peaks),
                minimumBlockPeak=minimum_peak, recordingReport=report)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--direct", action="store_true")
    parser.add_argument("--show", choices=("a", "b"))
    parser.add_argument("--expect-progress", action="store_true")
    parser.add_argument("--replace-loaded-deck", action="store_true",
                        help="Check receive progress while a paused track is retained in the destination deck")
    parser.add_argument("--verify-variable-fx", action="store_true",
                        help="Verify both booths change Auto FX tempo at an imported beatgrid boundary")
    parser.add_argument("--verify-variable-quantize", action="store_true",
                        help="Verify quantized seeks and hot cues land on imported beats after a tempo change")
    parser.add_argument("--profile-waveforms", action="store_true",
                        help="Sample native waveform repaint cadence with the Performance panel open")
    parser.add_argument("--reduce-moving-waveforms", action="store_true",
                        help="Enable and verify lower-detail scrolling on the visible test booth")
    args = parser.parse_args()
    if os.name != "nt":
        parser.error("This rehearsal currently uses the Windows desktop package")
    if args.replace_loaded_deck and not args.expect_progress:
        parser.error("--replace-loaded-deck requires --expect-progress")
    if args.profile_waveforms and not args.show:
        parser.error("--profile-waveforms requires --show")
    if args.reduce_moving_waveforms and not args.profile_waveforms:
        parser.error("--reduce-moving-waveforms requires --profile-waveforms")
    exe, out = args.exe.resolve(strict=True), args.out.resolve()
    if exe.with_name("syzygy-engine-x64.exe").exists():
        parser.error("Use the source-only Windows package")
    out.mkdir(parents=True, exist_ok=False)
    prepared = make_track(out / "prepared.wav", 24000, 45, 440)
    incoming = make_track(out / "unprepared.wav", 48000, 180, 330)
    prepared_bands = bytes([32, 64, 96]) * (45 * 150)
    if args.profile_waveforms:
        # Exercise different heights and colour layers as the waveform scrolls.
        bands = bytearray()
        for column in range(45 * 150):
            envelope = math.exp(-(column % 75) / 20)
            bands.extend(int(10 + envelope * (48 + 29 * math.sin(column * frequency)))
                         for frequency in (.09, .23, .37))
        prepared_bands = bands
    with incoming.open("rb") as source:
        expected_identity = hashlib.file_digest(source, "sha256").hexdigest()
    tools = Path(__file__).resolve().parent
    booths = []
    samples = []
    result = {"status": "FAIL"}
    with (out / "service.log").open("w", encoding="utf-8") as service_log:
        service = subprocess.Popen(
            [str(exe.with_name("node.exe")), str(tools / "room-test-service.mjs")],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=service_log,
            creationflags=subprocess.CREATE_NO_WINDOW)
        try:
            url = json.loads(service.stdout.readline())["url"]
            room = None
            for name in ("a", "b"):
                reduced = args.reduce_moving_waveforms and name == args.show
                booth = Booth(name, out, exe, url, room, args.direct, reduced)
                booths.append(booth)
                ready = wait_for(
                    lambda: (r if (r := booth.report())["recording"]
                             and r["session"]["phase"] == "joined" else None),
                    f"{name} joins and records")
                assert ready["sourceSoftware"] and not ready["audioDeviceOpened"]
                assert not ready["engineSimulation"]
                room = ready["session"]["room"]
                if args.show == name:
                    if args.profile_waveforms:
                        booth.command(t="performance-ui", action="show-booth")
                        wait_for(lambda: booth.report()["performancePolling"], "waveform performance polling")
                        assert booth.report()["performance"].get("reducedMovingWaveformDetail", False) == reduced
                    else:
                        booth.command(t="library-ui", action="show-window")
            a, b = booths

            def reports():
                return {booth.name: booth.report() for booth in booths}

            def both(test):
                return all(test(r) for r in reports().values())

            def record_sample(stage):
                for name, r in reports().items():
                    old, new = r["decks"][:2]
                    assert old["nativePlaying"] and r["recording"] and not r["errors"], (name, stage, r["errors"])
                    row = dict(client=name, stage=stage, at=time.monotonic(),
                               sequence=r["probeSequence"], frame=r["recordingReport"]["acceptedFrames"],
                               position=old["rawPosition"], loop=r["messageLoop"],
                               loadPending=(new["analysisInFlight"] or new["localPreparing"] or
                                            (args.replace_loaded_deck and new["identity"] != expected_identity and
                                             r["message"] == "Preparing replacement track in background")),
                               analysisHash=new["analysisHash"], loadLabel=new["metadata"],
                               secondReady=new["ready"] and new["identity"] == expected_identity,
                               loadIdentity=new["identity"], loadNativeId=new["nativeTrackId"],
                               session=r["session"]["transportPath"])
                    if args.profile_waveforms and name == args.show:
                        row["waveforms"] = r["performance"]["waveforms"]["decks"]
                    samples.append(row)

            def hold(stage, seconds):
                end = time.monotonic() + seconds
                while time.monotonic() < end:
                    record_sample(stage)
                    time.sleep(.025)

            change_at = 4.125 if args.verify_variable_quantize else 4.
            beats = ([dict(timeSec=beat * .5) for beat in range(8)]
                     + [dict(timeSec=change_at + beat * .75) for beat in range(55)]
                     if args.verify_variable_fx or args.verify_variable_quantize else [])
            a.command(t="load", deck=0, source=str(prepared), preparation=dict(
                prepared=True, bpm=120, firstBeatSec=0, key="6A",
                title="Prepared reference", variable=bool(beats), beats=beats,
                threeBand=base64.b64encode(prepared_bands).decode(),
                rgb="", hotCues=[]))
            wait_for(lambda: both(lambda r: r["decks"][0]["ready"] and
                                   r["decks"][0]["gridBpm"] == 120), "prepared deck ready")
            if args.profile_waveforms:
                # Let both booths settle into their paused display cadence.
                time.sleep(.5)
            a.command(t="play", deck=0)
            wait_for(lambda: both(lambda r: r["decks"][0]["nativePlaying"] and
                                   r["decks"][0]["rawPosition"] > .5), "prepared deck playing")
            hold("prepared", 2)
            fx_tempo = {}
            if args.verify_variable_fx:
                def fx_at(bps, label):
                    def matching():
                        observed = {name: r["fxGrid"] for name, r in reports().items()}
                        return observed if all(
                            row and abs(row["bps"] - bps) < 1e-8 for row in observed.values()) else None

                    fx_tempo[label] = wait_for(matching, label, seconds=5)

                fx_at(2., "120 BPM before tempo change")
                fx_at(4 / 3, "80 BPM after tempo change")
                edge = fx_tempo["80 BPM after tempo change"]
                assert all(7.9 < row["phase"] < 8.4 for row in edge.values()), edge
                a.command(t="fx-control", path="fx.bpm", value=135)
                a.command(t="fx-control", path="fx.automatic", value=0)
                fx_at(2.25, "135 BPM manual override")
                a.command(t="fx-control", path="fx.automatic", value=1)
                fx_at(4 / 3, "80 BPM after returning to Auto")
            retained = None
            if args.replace_loaded_deck:
                spare = make_track(out / "paused-spare.wav", 24000, 20, 550)
                spare_identity = hashlib.sha256(spare.read_bytes()).hexdigest()
                a.command(t="load", deck=1, source=str(spare), preparation=dict(
                    prepared=True, bpm=121, firstBeatSec=0, key="6A", title="Paused spare", variable=False,
                    beats=[], threeBand=base64.b64encode(prepared_bands[:20 * 150 * 3]).decode(), hotCues=[]))
                wait_for(lambda: both(lambda r: r["decks"][1]["ready"] and
                                       r["decks"][1]["identity"] == spare_identity), "paused spare deck installed")
                retained = a.report()["decks"][1]
                assert retained["nativeTrackId"] > 0 and not retained["nativePlaying"]
            if args.expect_progress:
                a.command(t="hold-shared-preparation", deck=1)
                wait_for(lambda: a.report()["commandId"] == len(a.commands),
                         "receiver preparation test gate armed")
            began = time.monotonic()
            b.command(t="load", deck=1, source=str(incoming))
            preparation_released = False

            def loaded():
                nonlocal preparation_released
                record_sample("loading")
                rs = reports()
                if args.expect_progress and rs["a"]["preparationHeld"] and not preparation_released:
                    incoming_deck = rs["a"]["decks"][1]
                    if retained is not None:
                        for key in ("identity", "nativeTrackId", "unloadCalls", "uploadCalls"):
                            assert incoming_deck[key] == retained[key], (key, incoming_deck, retained)
                        assert not incoming_deck["nativePlaying"]
                    else:
                        assert not incoming_deck["ready"]
                    assert incoming_deck["metadata"] == "Preparing shared track...", incoming_deck["metadata"]
                    a.command(t="release-shared-preparation")
                    preparation_released = True
                return rs if all(r["decks"][1]["ready"] and
                                 r["decks"][1]["identity"] == expected_identity and
                                 r["decks"][1]["gridBpm"] > 0 and
                                 r["decks"][1]["waveBytes"] > 0 for r in rs.values()) else None

            settled = wait_for(loaded, "unprepared deck transferred and analyzed", seconds=20)
            load_elapsed = time.monotonic() - began
            sender = settled["b"]["decks"][1]
            receiver = settled["a"]["decks"][1]
            assert sender["analysisWorker"], sender
            assert receiver["sharedAnalysis"] and not receiver["analysisWorker"], receiver
            assert sender["analysisHash"] and sender["analysisHash"] == receiver["analysisHash"]
            assert sender["identity"] == receiver["identity"] == expected_identity
            assert abs(sender["gridBpm"] - 120) < .1
            assert (sender["gridBpm"], sender["gridOrigin"], sender["waveBytes"]) == (
                receiver["gridBpm"], receiver["gridOrigin"], receiver["waveBytes"])
            progress = []
            if args.expect_progress:
                prefix = "Receiving shared track "
                progress = sorted({int(row["loadLabel"][len(prefix):-1]) for row in samples
                                   if row["client"] == "a" and row["loadLabel"].startswith(prefix)})
                assert len(progress) >= 3 and 0 < progress[0] < progress[-1] < 100, progress
                if retained is not None:
                    for row in samples:
                        if row["client"] == "a" and row["loadLabel"].startswith(prefix):
                            assert row["loadIdentity"] == retained["identity"]
                            assert row["loadNativeId"] == retained["nativeTrackId"]
                assert any(row["client"] == "a" and row["loadLabel"] == "Preparing shared track..." for row in samples)
                assert not receiver["metadata"].startswith(("Receiving shared track", "Preparing shared track"))
            hold("both-loaded", 1)
            b.command(t="play", deck=1)
            wait_for(lambda: both(lambda r: r["decks"][1]["nativePlaying"]), "both decks playing")
            hold("both-playing", 2)
            if args.verify_variable_quantize:
                before = b.report()
                master = before["decks"][0]
                assert master["tempoMaster"] and master["rawPosition"] > change_at
                assert not master["loop"]["active"] and abs(master["rate"] - 1.) < 1e-8
                b.command(t="quantize", deck=1, on=True, division=4)
                wait_for(lambda: b.report()["commandId"] == len(b.commands), "beat quantize enabled")
                anchor = master["transportAtNow"]
                result["variableQuantize"] = {}

                def verify_placement(label, target, loop=None):
                    def placement(report):
                        return next((fact for fact in report["session"]["deckFacts"]
                                     if fact["deck"] == 1 and fact["t"] == "deck-loop"
                                     and (fact.get("placement") or {}).get("pos") == target), None)

                    own = wait_for(lambda: placement(b.report()), f"{label} published")
                    remote = wait_for(lambda: placement(a.report()), f"{label} delivered")
                    assert own == remote
                    projected = anchor["pos"] + (own["at"] - anchor["at"]) * .001 * anchor["rate"]
                    audible = projected
                    choices = [beat["timeSec"] for beat in beats]
                    if loop:
                        start, end = loop
                        assert projected >= end
                        length = end - start
                        phase = (projected - start) % length
                        audible = start if length - phase < 1e-7 else start + phase
                        choices = [point for point in choices[::4] if start <= point < end]
                    boundary = min(choices, key=lambda point: abs(point-audible))
                    evidence = dict(projectedMasterSeconds=projected, audibleMasterSeconds=audible,
                                    nearestBeatSeconds=boundary,
                                    deadline=own["at"], resolvedTargetSeconds=target)
                    result["variableQuantize"][label] = evidence
                    assert abs(audible - boundary) < 1e-6, evidence
                    wait_for(lambda: both(lambda r: r["decks"][1]["nativePlaying"] and
                                          target <= r["decks"][1]["rawPosition"] < target + 1.),
                             f"both native decks apply {label}")

                b.command(t="seek", deck=1, position=30.)
                verify_placement("seek", 30.)
                a.command(t="cue-edit", deck=1, slot=0,
                          cue=dict(timeSec=36., comment="Imported-grid timing check", color=dict(r=100, g=200, b=100)))
                wait_for(lambda: both(lambda r: r["decks"][1]["cueA"] == 36.), "hot cue installed")
                b.command(t="hot", deck=1, slot=0)
                verify_placement("hot cue", 36.)
                start, end = change_at, change_at + 1.25
                a.command(t="loop-edit", deck=0,
                          state=dict(active=True, hasLoop=True, start=start, end=end, beats=5./3, pending=None),
                          placement=dict(pos=start + .375, rate=1., playing=True))
                wait_for(lambda: both(lambda r: r["decks"][0]["loop"]["active"] and
                                      end + .25 < r["decks"][0]["rawPosition"] < end + 2.5 and
                                      start <= r["decks"][0]["renderedPosition"] < end),
                         "master audibly wraps an irregular loop")
                anchor = b.report()["decks"][0]["transportAtNow"]
                assert anchor["pos"] == start + .375
                b.command(t="quantize", deck=1, on=True, division=5)
                wait_for(lambda: b.report()["commandId"] == len(b.commands), "bar quantize enabled")
                b.command(t="seek", deck=1, position=42.)
                verify_placement("bar seek across master loop wrap", 42., (start, end))
            metrics = {}
            for booth in booths:
                rows = [row for row in samples if row["client"] == booth.name]
                assert all(row["session"] == ("direct" if args.direct else "relay") for row in rows)
                if booth is b:
                    assert any(row["loadPending"] for row in rows if row["stage"] == "loading")
                for left, right in zip(rows, rows[1:]):
                    assert right["position"] >= left["position"] - .005, (left, right)
                elapsed_audio = (rows[-1]["frame"] - rows[0]["frame"]) / 48000
                assert abs(rows[-1]["position"] - rows[0]["position"] - elapsed_audio) < .05, booth.name
                metrics[booth.name] = dict(
                    firstAnalysisReportSeconds=next(row["at"] - began for row in rows
                                                    if row["loadIdentity"] == expected_identity and row["analysisHash"]),
                    firstReadyReportSeconds=next(row["at"] - began for row in rows if row["secondReady"]))
                for stage in ("prepared", "loading", "both-loaded", "both-playing"):
                    phase = [row for row in rows if row["stage"] == stage]
                    unique = [row for index, row in enumerate(phase)
                              if index == 0 or row["sequence"] != phase[index - 1]["sequence"]]
                    intervals = [(y["at"] - x["at"]) * 1000 for x, y in zip(unique, unique[1:])]
                    metrics[booth.name][stage] = dict(
                        reports=len(unique), uiAtEnd=phase[-1]["loop"],
                        reportGapP95Ms=percentile(intervals, .95) if intervals else None,
                        reportGapMaxMs=max(intervals, default=None))
                    if args.profile_waveforms and booth.name == args.show:
                        moving = (0, 1) if stage == "both-playing" else (0,)
                        reports_by_deck = {}
                        for index in moving:
                            waves = [row["waveforms"][index] for row in unique]
                            valid = [wave for wave in waves if wave["moving"] and wave["visible"]
                                     and wave["paintsPerSecond"] is not None]
                            assert valid, (stage, index, "no visible moving waveform")
                            rates = [wave["paintsPerSecond"] for wave in valid]
                            median_rate = percentile(rates, .5)
                            assert median_rate >= 40, (stage, index, median_rate, "slow moving waveform")
                            reports_by_deck[str(index)] = dict(
                                paintRateMedian=median_rate,
                                paintRateMinimum=min(rates),
                                windowEndIntervalMs=valid[-1]["intervalMs"],
                                windowEndPaintDurationMs=valid[-1]["paintCallbackDurationMs"])
                        metrics[booth.name][stage]["waveforms"] = reports_by_deck
                assert booth.process.wait(timeout=36) == 0
                final = booth.report()
                assert final["status"] == "CAPTURED" and final["nativeServoDropped"] == 0
                assert all(deck["snaps"] == 0 for deck in final["servo"])
                metrics[booth.name]["audio"] = programme_evidence(booth, rows[0]["frame"], rows[-1]["frame"])
            result.update(status="PASS", buildSha256=hashlib.sha256(exe.read_bytes()).hexdigest(),
                          visibleBooth=args.show, transport="direct" if args.direct else "relay",
                          loadElapsedSeconds=load_elapsed, secondDeckBpm=sender["gridBpm"],
                          analysisHash=sender["analysisHash"], visibleProgressPercent=progress, metrics=metrics)
            if retained is not None:
                result["retainedReceiverTrack"] = dict(identity=retained["identity"], nativeTrackId=retained["nativeTrackId"],
                                                       replacementNativeTrackId=receiver["nativeTrackId"])
            if args.verify_variable_fx:
                result["variableFxTempo"] = fx_tempo
            if args.profile_waveforms:
                result["reducedMovingWaveformDetail"] = args.reduce_moving_waveforms
                result["waveformScope"] = ("Native main-waveform repaint callbacks with the Performance panel open. "
                                           "Rates use a trailing second, intervals and costs use up to 128 recent paints. "
                                           "These measurements do not observe display presentation.")
        except Exception as error:
            result["error"] = repr(error)
            result["receiverLabels"] = sorted({row["loadLabel"] for row in samples if row["client"] == "a"})
            raise
        finally:
            for booth in booths:
                if booth.process.poll() is None:
                    booth.process.terminate()
                    booth.process.wait(timeout=5)
            service.stdin.close()
            service.wait(timeout=5)
            (out / "samples.json").write_text(json.dumps(samples, indent=2), encoding="utf-8")
            (out / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
