"""Drop a listed prepared library track after its audio file is removed."""
import argparse, array, hashlib, importlib, json, os, pathlib, struct, subprocess, time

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

def fields(booth, index):
    row = booth.report()["decks"][index]
    return {k: row[k] for k in ("identity", "nativeTrackId", "gridBpm", "gridOrigin", "cueBank")}

audio = probe.make_track(out / "library-audio.wav", 24000, 30, 220)
target_audio = probe.make_track(out / "target-audio.wav", 24000, 7, 330)
db = collection_fixture.write_fixture(out / "collection", audio)
hidden = out / "library-audio-away.wav"
b = None
service = None
evidence = {"status": "FAIL"}
try:
    service = subprocess.Popen([str(exe.with_name("node.exe")),
                                str(pathlib.Path(__file__).with_name("room-test-service.mjs").resolve())],
                               stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=(out / "service.log").open("w"),
                               creationflags=subprocess.CREATE_NO_WINDOW)
    url = json.loads(service.stdout.readline())["url"]
    b = probe.Booth("a", out, exe, url, None, False, False, offline_solo=True)
    probe.wait_for(lambda: b.report()["recording"], "offline probe ready")

    def send(action):
        b.command(**action)
        probe.wait_for(lambda: b.report()["commandId"] == len(b.commands), "command processed")

    def library_source(root):
        send(dict(t="library-ui", action="source", root=str(root)))
        probe.wait_for(lambda: b.report()["libraryState"]["tracks"] == 2, "library listed")

    def payload_for(content_id):
        rows = b.report()["libraryState"]["rows"]
        row = next(i for i, item in enumerate(rows) if item["contentId"] == content_id)
        send(dict(t="library-ui", action="select", row=row))
        probe.wait_for(lambda: b.report()["libraryState"]["drag"].get("contentId") == content_id,
                       f"{content_id} selected")
        return b.report()["libraryState"]["drag"]

    def wait_missing_error():
        def state():
            row = b.report()
            deck = row["decks"][1]
            text = (deck["metadata"] + " " + deck["metadataTooltip"] + " " + row["message"]).lower()
            if "native audio ready" in text:
                return None
            if not ("unavailable" in text or "cannot load" in text or
                    "library read failed" in text or "no such file" in text):
                return None
            return row if (not deck["ready"] or deck["identity"] != "") else None
        return probe.wait_for(state, "useful missing-audio error", 15)

    library_source(db)
    payload = payload_for("alpha")
    send(dict(t="library-ui", action="drop", deck=0, payload=payload))
    probe.wait_for(lambda: b.report()["decks"][0]["ready"], "initial prepared library load")
    send(dict(t="ui-control", path="ch0.fader", value=.8))
    send(dict(t="play", deck=0))
    probe.wait_for(lambda: b.report()["decks"][0]["nativePlaying"], "original deck playing")
    original = fields(b, 0)
    accepted = b.report()["recordingReport"]["acceptedFrames"]

    # Empty target: the library entry stays listed while only the audio is moved.
    audio.rename(hidden)
    assert not audio.exists() and hidden.exists()
    time.sleep(.3)
    assert b.report()["decks"][0]["nativePlaying"] and b.report()["recording"]
    assert b.report()["libraryState"]["tracks"] == 2
    send(dict(t="library-ui", action="drop", deck=1, payload=payload))
    failed = wait_missing_error()
    assert b.report()["decks"][1]["identity"] == ""
    assert fields(b, 0) == original and b.report()["decks"][0]["nativePlaying"]
    assert b.report()["recordingReport"]["acceptedFrames"] > accepted
    evidence["emptyTarget"] = {"error": failed["decks"][1]["metadata"],
        "tooltip": failed["decks"][1]["metadataTooltip"], "message": failed["message"],
        "original": fields(b, 0), "recordingFrames": b.report()["recordingReport"]["acceptedFrames"]}

    hidden.rename(audio)
    send(dict(t="library-ui", action="drop", deck=1, payload=payload))
    probe.wait_for(lambda: b.report()["decks"][1]["ready"] and b.report()["decks"][1]["identity"] != "",
                   "empty target retry loads after restore", 15)
    evidence["emptyTarget"]["restored"] = fields(b, 1)
    assert b.report()["decks"][0]["nativePlaying"] and b.report()["recording"]

    # Populated target: a different prepared track is loaded and paused.
    send(dict(t="load", deck=1, source=str(target_audio), preparation=prepared("Target", 126)))
    probe.wait_for(lambda: b.report()["decks"][1]["ready"] and
                   b.report()["decks"][1]["identity"] == hashlib.sha256(target_audio.read_bytes()).hexdigest(),
                   "different target track loaded")
    target = fields(b, 1)
    library_source(db)
    payload = payload_for("alpha")
    accepted = b.report()["recordingReport"]["acceptedFrames"]
    audio.rename(hidden)
    time.sleep(.3)
    assert b.report()["decks"][0]["nativePlaying"] and b.report()["recording"]
    send(dict(t="library-ui", action="drop", deck=1, payload=payload))
    failed = wait_missing_error()
    assert fields(b, 1) == target, (target, fields(b, 1))
    assert fields(b, 0) == original and b.report()["decks"][0]["nativePlaying"]
    assert b.report()["recordingReport"]["acceptedFrames"] > accepted
    evidence["populatedTarget"] = {"error": failed["decks"][1]["metadata"],
        "tooltip": failed["decks"][1]["metadataTooltip"], "message": failed["message"],
        "target": target, "targetAfter": fields(b, 1),
        "recordingFrames": b.report()["recordingReport"]["acceptedFrames"]}

    hidden.rename(audio)
    send(dict(t="library-ui", action="drop", deck=1, payload=payload))
    probe.wait_for(lambda: b.report()["decks"][1]["ready"] and
                   b.report()["decks"][1]["identity"] == hashlib.sha256(audio.read_bytes()).hexdigest(),
                   "populated target retry loads after restore", 15)
    evidence["populatedTarget"]["restored"] = fields(b, 1)
    assert b.report()["decks"][0]["nativePlaying"] and b.report()["recording"]
    assert fields(b, 0) == original

    # The on-air guard is intentional and remains separate from missing media.
    payload = payload_for("alpha")
    before_guard = fields(b, 0)
    send(dict(t="library-ui", action="drop", deck=0, payload=payload))
    probe.wait_for(lambda: "Pause this deck" in b.report()["message"], "on-air deck guard")
    assert fields(b, 0) == before_guard and b.report()["decks"][0]["nativePlaying"]
    evidence["onAirGuard"] = {"message": b.report()["message"], "deck": fields(b, 0)}

    b.command(t="finish-probe")
    assert b.process.wait(timeout=20) == 0
    final = b.report()
    assert final["status"] == "CAPTURED"
    channels, rate, samples = read_float_wav(out / "a.wav")
    frames = len(samples) // channels
    report = final["recordingReport"]
    assert report["acceptedFrames"] == report["writtenFrames"] == frames, (report, frames)
    assert report["droppedFrames"] == 0
    evidence["probeStatus"] = final["status"]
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
