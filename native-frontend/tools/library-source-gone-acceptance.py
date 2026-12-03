"""Remove an entire library source while one of its tracks is on air."""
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
source = out / "collection"
hidden = out / "collection-away"
db = collection_fixture.write_fixture(source, audio)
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
    probe.wait_for(lambda: b.report()["recording"], "probe ready")

    def send(action):
        b.command(**action)
        probe.wait_for(lambda: b.report()["commandId"] == len(b.commands), "command processed")

    def source_ready():
        state = b.report()["libraryState"]
        return state["reading"] is False and state["tracks"] == 2

    send(dict(t="library-ui", action="source", root=str(db)))
    probe.wait_for(source_ready, "source listed")
    send(dict(t="library-ui", action="select", row=0))
    probe.wait_for(lambda: b.report()["libraryState"]["drag"].get("contentId") == "alpha", "alpha selected")
    payload = b.report()["libraryState"]["drag"]
    send(dict(t="library-ui", action="drop", deck=0, payload=payload))
    probe.wait_for(lambda: b.report()["decks"][0]["ready"], "library track ready")
    send(dict(t="ui-control", path="ch0.fader", value=.8))
    send(dict(t="play", deck=0))
    probe.wait_for(lambda: b.report()["decks"][0]["nativePlaying"], "library track playing")
    send(dict(t="library-ui", action="show-window"));send(dict(t="library-ui", action="show"))
    original = {k: b.report()["decks"][0][k] for k in ("identity", "nativeTrackId", "gridBpm", "gridOrigin", "cueBank")}
    accepted = b.report()["recordingReport"]["acceptedFrames"]

    source.rename(hidden)
    assert not source.exists() and hidden.exists()
    time.sleep(8.0)
    gone = b.report()
    library_gone = gone["libraryState"]
    assert "unavailable" in library_gone["status"].lower() or "read failed" in library_gone["status"].lower(), library_gone
    assert library_gone["tracks"] == 2, library_gone
    assert gone["decks"][0]["nativePlaying"] and gone["recording"]
    assert gone["recordingReport"]["acceptedFrames"] > accepted
    assert {k: gone["decks"][0][k] for k in original} == original
    evidence["sourceGone"] = {"libraryState": gone["libraryState"],
        "deck0": {k: gone["decks"][0][k] for k in original},
        "recordingFrames": gone["recordingReport"]["acceptedFrames"]}

    hidden.rename(source)
    time.sleep(.4)
    send(dict(t="library-ui", action="source", root=str(db)))
    probe.wait_for(source_ready, "restored source listed")
    send(dict(t="library-ui", action="select", row=0))
    probe.wait_for(lambda: b.report()["libraryState"]["drag"].get("contentId") == "alpha", "restored alpha selected")
    payload = b.report()["libraryState"]["drag"]
    send(dict(t="library-ui", action="drop", deck=1, payload=payload))
    probe.wait_for(lambda: b.report()["decks"][1]["ready"] and
                   b.report()["decks"][1]["identity"] == hashlib.sha256(audio.read_bytes()).hexdigest(),
                   "restored collection load")
    restored = b.report()
    assert restored["decks"][0]["nativePlaying"] and restored["recording"]
    assert {k: restored["decks"][0][k] for k in original} == original
    evidence["restored"] = {"libraryState": restored["libraryState"],
        "deck1": {k: restored["decks"][1][k] for k in ("identity", "nativeTrackId", "ready")}}

    b.command(t="finish-probe")
    assert b.process.wait(timeout=20) == 0
    final = b.report()
    assert final["status"] == "CAPTURED"
    channels, rate, samples = read_float_wav(out / "a.wav")
    frames = len(samples) // channels
    report = final["recordingReport"]
    assert report["acceptedFrames"] == report["writtenFrames"] == frames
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
