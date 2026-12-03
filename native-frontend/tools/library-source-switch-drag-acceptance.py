"""Switch library sources after a drag begins, then drop the frozen payload."""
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

audio_a = probe.make_track(out / "catalogue-a.wav", 24000, 8, 220)
audio_b = probe.make_track(out / "catalogue-b.wav", 24000, 8, 520)
db_a = collection_fixture.write_fixture(out / "catalogue-a", audio_a)
db_b = collection_fixture.write_fixture(out / "catalogue-b", audio_b)
base = probe.make_track(out / "base.wav", 24000, 12, 330)
a_id = hashlib.sha256(audio_a.read_bytes()).hexdigest()
b_id = hashlib.sha256(audio_b.read_bytes()).hexdigest()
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

    b.command(t="load", deck=0, source=str(base), preparation=prepared("Base", 120))
    probe.wait_for(lambda: b.report()["decks"][0]["ready"], "base ready")
    send(dict(t="ui-control", path="ch0.fader", value=.8))
    send(dict(t="play", deck=0))
    probe.wait_for(lambda: b.report()["decks"][0]["nativePlaying"], "base playing")
    original = {k: b.report()["decks"][0][k] for k in ("identity", "nativeTrackId", "gridBpm", "gridOrigin", "cueBank")}
    accepted = b.report()["recordingReport"]["acceptedFrames"]

    send(dict(t="library-ui", action="source", root=str(db_a)))
    probe.wait_for(lambda: b.report()["libraryState"]["tracks"] == 2, "source A listed")
    send(dict(t="library-ui", action="select", row=0))
    probe.wait_for(lambda: b.report()["libraryState"]["drag"].get("contentId") == "alpha", "A alpha drag")
    frozen = b.report()["libraryState"]["drag"]
    assert frozen["root"] == str(db_a), frozen

    send(dict(t="library-ui", action="source", root=str(db_b)))
    def source_b_ready():
        state = b.report()["libraryState"]
        rows = state["rows"]
        return state["reading"] is False and len(rows) == 2 and \
            all(row.get("filePath") == str(audio_b) for row in rows)
    probe.wait_for(source_b_ready, "source B listed and settled")
    source_b = b.report()["libraryState"]
    evidence["sourceB"] = {"reading": source_b["reading"], "tracks": source_b["tracks"],
        "rows": [{"contentId": row["contentId"], "filePath": row["filePath"]} for row in source_b["rows"]]}
    drop_start = b.report()["recordingReport"]["acceptedFrames"]
    send(dict(t="library-ui", action="drop", deck=1, payload=frozen))
    probe.wait_for(lambda: b.report()["decks"][1]["ready"] or
                   ("cannot load" in b.report()["message"].lower()) or
                   ("unavailable" in b.report()["message"].lower()), "frozen drop outcome", 15)
    after = b.report()
    dropped = {k: after["decks"][1][k] for k in ("identity", "nativeTrackId", "ready")}
    if after["decks"][1]["ready"]:
        assert dropped["identity"] == a_id, (dropped, a_id, b_id)
    else:
        assert dropped["identity"] != b_id
    assert {k: after["decks"][0][k] for k in original} == original
    assert after["decks"][0]["nativePlaying"] and after["recording"]
    drop_end = after["recordingReport"]["acceptedFrames"]
    assert drop_end > drop_start
    evidence["frozenDrop"] = {"frozen": frozen, "after": dropped, "message": after["message"],
        "deck0": {k: after["decks"][0][k] for k in original},
        "recordingStart": drop_start, "recordingEnd": drop_end, "recordingGrowth": drop_end - drop_start}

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
