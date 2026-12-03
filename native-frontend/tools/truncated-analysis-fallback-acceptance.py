"""Load a collection track with intact audio but truncated analysis data."""
import argparse, array, hashlib, importlib, json, pathlib, struct, subprocess, time

probe = importlib.import_module("mixed-analysis-playback-acceptance")
prepared = importlib.import_module("shared-track-replacement-acceptance").prepared
import collection_fixture

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--exe", type=pathlib.Path, required=True)
parser.add_argument("--out", type=pathlib.Path, required=True)
args = parser.parse_args()
exe, out = args.exe.resolve(strict=True), args.out.resolve()
out.mkdir(parents=True, exist_ok=True)

def read_float_wav(path):
    data = path.read_bytes()
    if data[:4] != b"RIFF" or data[8:12] != b"WAVE":
        raise AssertionError("programme is not RIFF/WAVE")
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
        raise AssertionError("programme WAV has no fmt/data")
    audio_format, channels, rate, _, _, bits = fmt
    if audio_format != 3 or bits != 32:
        raise AssertionError(f"unexpected programme format {audio_format}/{bits}")
    samples = array.array("f")
    samples.frombytes(payload[:len(payload) // 4 * 4])
    return channels, rate, samples

audio = probe.make_track(out / "library-audio.wav", 24000, 20, 220)
base = probe.make_track(out / "base.wav", 24000, 40, 330)
source = out / "collection"
db = collection_fixture.write_fixture(source, audio)
analysis = source / "share/ANLZ/track.DAT"
valid_analysis = analysis.read_bytes()
analysis.write_bytes(valid_analysis[:100])
assert len(analysis.read_bytes()) == 100 and audio.exists()
audio_bytes = audio.read_bytes()
truncated_bytes = analysis.read_bytes()
audio_hash = hashlib.sha256(audio_bytes).hexdigest()
analysis_hash = hashlib.sha256(truncated_bytes).hexdigest()
assert len(truncated_bytes) == 100
b = None
service = None
evidence = {"status": "FAIL", "truncatedAnalysisBytes": 100, "validAnalysisBytes": len(valid_analysis),
            "audioSha256": audio_hash, "truncatedAnalysisSha256": analysis_hash}
try:
    service = subprocess.Popen([str(exe.with_name("node.exe")),
                                str(pathlib.Path(__file__).with_name("room-test-service.mjs").resolve())],
                               stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=(out / "service.log").open("w"),
                               creationflags=subprocess.CREATE_NO_WINDOW)
    url = json.loads(service.stdout.readline())["url"]
    b = probe.Booth("a", out, exe, url, None, False, False, offline_solo=True)
    probe.wait_for(lambda: b.report()["recording"], "probe ready")

    def send(action):
        b.command(**action)
        probe.wait_for(lambda: b.report()["commandId"] == len(b.commands), "command processed")

    send(dict(t="load", deck=0, source=str(base), preparation=prepared("Base", 120)))
    probe.wait_for(lambda: b.report()["decks"][0]["ready"], "base ready")
    send(dict(t="ui-control", path="ch0.fader", value=.8))
    send(dict(t="play", deck=0))
    probe.wait_for(lambda: b.report()["decks"][0]["nativePlaying"], "base playing")
    original = {k: b.report()["decks"][0][k] for k in ("identity", "nativeTrackId", "gridBpm", "gridOrigin", "cueBank")}
    accepted = b.report()["recordingReport"]["acceptedFrames"]

    send(dict(t="library-ui", action="source", root=str(db)))
    probe.wait_for(lambda: b.report()["libraryState"]["tracks"] == 2, "source listed")
    send(dict(t="library-ui", action="select", row=0))
    probe.wait_for(lambda: b.report()["libraryState"]["drag"].get("contentId") == "alpha", "alpha selected")
    payload = b.report()["libraryState"]["drag"]
    drop_start = b.report()["recordingReport"]["acceptedFrames"]
    send(dict(t="library-ui", action="drop", deck=1, payload=payload))

    def settled():
        row = b.report()
        spare = row["decks"][1]
        if spare["analysisInFlight"] or row["libraryState"]["reading"]:
            return None
        if spare["ready"] and spare["analysisWorker"] and spare["waveBytes"] > 0 and spare["gridBpm"] > 0:
            return row
        text = (spare["metadata"] + " " + spare["metadataTooltip"] + " " +
                row["message"] + " " + row["libraryState"]["status"]).lower()
        if not spare["ready"] and (spare["analysisError"] or "cannot load" in text or
                                   "analysis failed" in text or "invalid" in text):
            return row
        return None
    result = probe.wait_for(settled, "spare deck analysis fallback settles", 45)
    spare = result["decks"][1]
    text = (spare["metadata"] + " " + spare["metadataTooltip"] + " " +
            result["message"] + " " + result["libraryState"]["status"]).lower()
    fallback = bool(spare["ready"] and spare["analysisWorker"] and
                    spare["waveBytes"] > 0 and spare["gridBpm"] > 0 and
                    spare["metadata"].startswith("NATIVE"))
    clear_error = bool(not spare["ready"] and spare["analysisError"] and
                       ("analysis" in text or "failed" in text))
    assert fallback, (spare, result["message"], result["libraryState"]["status"])
    assert not clear_error and not spare["analysisError"], spare
    assert spare["identity"] == audio_hash, (spare["identity"], audio_hash)
    assert {k: result["decks"][0][k] for k in original} == original
    assert result["decks"][0]["nativePlaying"] and result["recording"]
    assert result["recordingReport"]["acceptedFrames"] > drop_start
    probe.wait_for(lambda: b.report()["recordingReport"]["acceptedFrames"] >= drop_start + 96000,
                   "two-second audible observation window", 15)
    fallback_end = b.report()["recordingReport"]["acceptedFrames"]
    audio_after = audio.read_bytes()
    analysis_after = analysis.read_bytes()
    source_unchanged = {
        "audioBytes": len(audio_after), "audioSha256": hashlib.sha256(audio_after).hexdigest(),
        "analysisBytes": len(analysis_after), "analysisSha256": hashlib.sha256(analysis_after).hexdigest(),
        "audioUnchanged": audio_after == audio_bytes, "analysisUnchanged": analysis_after == truncated_bytes}
    assert source_unchanged["audioUnchanged"], source_unchanged
    assert source_unchanged["analysisUnchanged"], source_unchanged
    evidence["spare"] = {"ready": spare["ready"], "analysisWorker": spare["analysisWorker"],
        "analysisError": spare["analysisError"], "metadata": spare["metadata"],
        "metadataTooltip": spare["metadataTooltip"], "message": result["message"],
        "libraryStatus": result["libraryState"]["status"], "analysisInFlight": spare["analysisInFlight"],
        "gridBpm": spare["gridBpm"], "gridOrigin": spare["gridOrigin"], "waveBytes": spare["waveBytes"],
        "identity": spare["identity"], "identityMatchesAudioHash": spare["identity"] == audio_hash,
        "fallback": fallback, "clearError": clear_error}
    evidence["sourceUnchanged"] = source_unchanged
    evidence["onAir"] = {"deck0": {k: result["decks"][0][k] for k in original},
        "recordingFrames": result["recordingReport"]["acceptedFrames"], "dropFrameStart": drop_start,
        "fallbackFrameEnd": fallback_end}

    b.command(t="finish-probe")
    assert b.process.wait(timeout=20) == 0
    final = b.report()
    assert final["status"] == "CAPTURED"
    channels, rate, samples = read_float_wav(out / "a.wav")
    frames = len(samples) // channels
    report = final["recordingReport"]
    assert report["acceptedFrames"] == report["writtenFrames"] == frames
    assert report["droppedFrames"] == 0
    fallback_programme = probe.programme_evidence(b, drop_start, fallback_end)
    assert fallback_programme["inspectedBlocks"] >= 200, fallback_programme
    evidence["probeStatus"] = final["status"]
    evidence["fallbackProgramme"] = fallback_programme
    evidence["finalWav"] = {"channels": channels, "rate": rate, "frames": frames,
        "acceptedFrames": report["acceptedFrames"], "writtenFrames": report["writtenFrames"],
        "droppedFrames": report["droppedFrames"]}
    evidence["status"] = "PASS"
except Exception as error:
    evidence["error"] = repr(error)
    raise
finally:
    if b is not None and b.process.poll() is None:
        b.process.terminate(); b.process.wait(timeout=5)
    if service is not None:
        service.stdin.close()
        try: service.wait(timeout=8)
        except subprocess.TimeoutExpired: service.kill(); service.wait(timeout=5)
    (out / "result.json").write_text(json.dumps(evidence, indent=2), encoding="utf-8")
print(json.dumps(evidence, indent=2))
