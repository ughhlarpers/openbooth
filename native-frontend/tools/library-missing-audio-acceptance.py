"""Drop a listed, prepared library track after its audio file is removed."""
import argparse, hashlib, importlib, json, os, pathlib, subprocess, time, wave

probe = importlib.import_module("mixed-analysis-playback-acceptance")
import collection_fixture

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--exe", type=pathlib.Path, required=True)
parser.add_argument("--out", type=pathlib.Path, required=True)
args = parser.parse_args()
exe, out = args.exe.resolve(strict=True), args.out.resolve()
out.mkdir(parents=True, exist_ok=True)

audio = probe.make_track(out / "library-audio.wav", 24000, 30, 220)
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
    ready = probe.wait_for(lambda: (r if (r := b.report())["recording"] else None), "offline probe ready")
    b.command(t="library-ui", action="source", root=str(db))
    probe.wait_for(lambda: b.report()["libraryState"]["tracks"] == 2, "library listed")
    rows = b.report()["libraryState"]["rows"]
    row = next(i for i, item in enumerate(rows) if item["contentId"] == "alpha")
    b.command(t="library-ui", action="select", row=row)
    probe.wait_for(lambda: b.report()["commandId"] == len(b.commands) and
                   b.report()["libraryState"]["drag"].get("contentId") == "alpha", "alpha selected")
    payload = b.report()["libraryState"]["drag"]
    assert payload and payload["contentId"] == "alpha"
    b.command(t="library-ui", action="drop", deck=0, payload=payload)
    probe.wait_for(lambda: b.report()["decks"][0]["ready"], "initial prepared library load")
    b.command(t="ui-control", path="ch0.fader", value=.8)
    b.command(t="play", deck=0)
    probe.wait_for(lambda: b.report()["decks"][0]["nativePlaying"], "original deck playing")
    original = {k: b.report()["decks"][0][k] for k in ("identity", "nativeTrackId", "prepared")}
    accepted = b.report()["recordingReport"]["acceptedFrames"]

    audio.rename(hidden)
    assert not audio.exists() and hidden.exists()
    time.sleep(.3)
    assert b.report()["decks"][0]["nativePlaying"] and b.report()["recording"]
    assert b.report()["libraryState"]["tracks"] == 2
    b.command(t="library-ui", action="drop", deck=1, payload=payload)
    def failed_state():
        row = b.report()
        deck = row["decks"][1]
        text = (deck["metadata"] + " " + deck["metadataTooltip"] + " " + row["message"]).lower()
        if "native audio ready" in text:
            return None
        return row if not deck["ready"] and ("unavailable" in text or "cannot load" in text or
                                               "library read failed" in text or "no such file" in text) else None
    failed = probe.wait_for(failed_state, "useful missing-audio error", 12)
    after = {k: b.report()["decks"][0][k] for k in original}
    assert after == original, (original, after)
    assert b.report()["decks"][0]["nativePlaying"] and b.report()["recording"]
    assert b.report()["recordingReport"]["acceptedFrames"] > accepted
    assert b.report()["libraryState"]["tracks"] == 2
    evidence["missing"] = {"error": failed["decks"][1]["metadata"],
                           "tooltip": failed["decks"][1]["metadataTooltip"],
                           "message": failed["message"], "original": after,
                           "recordingFrames": b.report()["recordingReport"]["acceptedFrames"]}

    hidden.rename(audio)
    b.command(t="library-ui", action="drop", deck=1, payload=payload)
    probe.wait_for(lambda: b.report()["decks"][1]["ready"] and
                   b.report()["decks"][1]["identity"] != "" , "retry loads after restore", 15)
    assert b.report()["decks"][0]["nativePlaying"] and b.report()["recording"]
    assert b.report()["decks"][0]["identity"] == original["identity"]
    evidence.update(status="PASS", restored=b.report()["decks"][1]["identity"],
                    originalStillPlaying=b.report()["decks"][0]["nativePlaying"],
                    recordingFrames=b.report()["recordingReport"]["acceptedFrames"])
    b.command(t="finish-probe")
    assert b.process.wait(timeout=20) == 0
    evidence["status"] = "CAPTURED"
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
