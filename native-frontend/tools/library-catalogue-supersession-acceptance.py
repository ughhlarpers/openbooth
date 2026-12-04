"""Switch catalogues while an isolated reader owns the library worker."""

import argparse
import importlib
import json
from pathlib import Path
import shutil
import time

import collection_fixture

probe = importlib.import_module("mixed-analysis-playback-acceptance")
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--exe", type=Path, required=True)
parser.add_argument("--out", type=Path, required=True)
args = parser.parse_args()
exe, out = args.exe.resolve(strict=True), args.out.resolve()
out.mkdir(parents=True)
# Only the test copy receives the delay. The delivered runtime stays intact.
runtime = out / "runtime"
shutil.copytree(exe.parent, runtime)
helper = runtime / "collection-library.mjs"
helper.rename(runtime / "collection-library-original.mjs")
early = out / "slow-reader.json"
late = out / "slow-reader-completed"
helper.write_text("""
import fs from 'node:fs/promises';
import path from 'node:path';
import {setTimeout as delay} from 'node:timers/promises';
const [operation, database, output] = process.argv.slice(2);
if (operation === 'catalog' && path.basename(path.dirname(database)) === 'slow') {
    await fs.writeFile(output, '{"partial":', {flag: 'wx'});
    await fs.writeFile(%s, JSON.stringify({output}));
    await delay(5000);
    await fs.writeFile(%s, 'completed');
    await fs.unlink(output);
}
await import('./collection-library-original.mjs');
""" % (json.dumps(str(early)), json.dumps(str(late))), encoding="utf-8")

audio = probe.make_track(out / "fixture.wav", 24000, 20, 220)
slow = collection_fixture.write_fixture(out / "slow", audio)
winner = collection_fixture.write_fixture(out / "winner", audio)
winner.write_bytes(collection_fixture.image(audio, title="Winning catalogue track"))
booth = probe.Booth("a", out, runtime / exe.name, "http://127.0.0.1:1", None, False, False,
                    offline_solo=True)
result = {"status": "FAIL"}
try:
    probe.wait_for(lambda: booth.report()["recording"], "software recording")
    booth.command(t="load", deck=0, source=str(audio))
    probe.wait_for(lambda: booth.report()["decks"][0]["ready"], "playing fixture ready")
    booth.batch(dict(t="ui-control", path="ch0.fader", value=.8), dict(t="play", deck=0))
    start = probe.wait_for(lambda: booth.report()["recordingReport"]["acceptedFrames"]
                           if booth.report()["decks"][0]["nativePlaying"] else None, "fixture playing")
    audio_id = booth.report()["decks"][0]["nativeTrackId"]

    booth.command(t="library-ui", action="source", root=str(slow))
    marker = probe.wait_for(lambda: json.loads(early.read_text(encoding="utf-8")), "slow reader started")
    partial = Path(marker["output"])
    scratch = Path(booth.report()["temporaryDirectory"])
    assert partial.parent == scratch and partial.name.startswith("library-") and partial.is_file()
    generation = booth.report()["libraryState"]["generation"]
    booth.command(t="library-ui", action="refresh-sources", roots=[])
    refreshed = probe.wait_for(lambda: current if (current := booth.report())["commandId"] == len(booth.commands)
                               else None, "older discovery result applied")
    pending = refreshed["libraryState"]
    result["libraryDuringStaleDiscovery"] = {key: pending[key] for key in ("generation", "reading", "status")}
    assert pending["reading"] and pending["generation"] == generation
    assert pending["status"] == "Reading rekordbox playlists...", pending["status"]
    assert refreshed["decks"][0]["nativePlaying"] and refreshed["decks"][0]["nativeTrackId"] == audio_id

    began = time.monotonic()
    booth.command(t="library-ui", action="source", root=str(winner))

    def winner_visible():
        report = booth.report()
        library = report["libraryState"]
        return report if not library["reading"] and library["rows"] and (
            library["rows"][0]["title"] == "Winning catalogue track") else None

    snapshot = probe.wait_for(winner_visible, "winning catalogue visible")
    result.update(winnerLoadMs=round((time.monotonic() - began) * 1000, 1),
                  obsoleteReaderCompleted=late.exists(), partialOutputRemoved=not partial.exists())
    assert snapshot["decks"][0]["nativePlaying"] and snapshot["decks"][0]["nativeTrackId"] == audio_id
    end = probe.wait_for(lambda: booth.report()["recordingReport"]["acceptedFrames"]
                         if booth.report()["recordingReport"]["acceptedFrames"] >= start + 48000
                         else None, "one second of programme")
    booth.command(t="finish-probe")
    assert booth.process.wait(timeout=10) == 0
    final = booth.report()
    assert final["status"] == "CAPTURED" and final["sourceSoftware"] and not final["audioDeviceOpened"]
    result["programme"] = probe.programme_evidence(booth, start, end)
    assert not result["obsoleteReaderCompleted"], "Superseded reader blocked the current catalogue"
    assert result["partialOutputRemoved"], "Cancelled reader left a partial result"
    result["status"] = "PASS"
except Exception as error:
    result["error"] = repr(error)
    raise
finally:
    if booth.process.poll() is None:
        booth.command(t="finish-probe")
        try:
            booth.process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            booth.process.kill()
            booth.process.wait(timeout=5)
    (out / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
print(json.dumps(result, indent=2))
