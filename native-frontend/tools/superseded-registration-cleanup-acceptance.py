"""Superseded pre-registration assets must release their temporary analysis/PCM."""
import argparse, array, cmath, hashlib, importlib, json, math, os, pathlib, struct, subprocess, time

probe = importlib.import_module("mixed-analysis-playback-acceptance")
prepared = importlib.import_module("shared-track-replacement-acceptance").prepared

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--exe", type=pathlib.Path, required=True)
parser.add_argument("--out", type=pathlib.Path, required=True)
args = parser.parse_args()
exe, out = args.exe.resolve(strict=True), args.out.resolve()
out.mkdir(parents=True, exist_ok=True)

def report(booth):
    row = booth.report()
    assert row["sourceSoftware"] and not row["audioDeviceOpened"]
    return row

def deck(booth):
    return report(booth)["decks"][0]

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

def tone_energy(samples, channels, rate, freq, seconds=.3):
    frames = len(samples) // channels
    count = min(frames, max(1, int(rate * seconds)))
    start = max(0, frames - count)
    omega = -2.0 * math.pi * freq / rate
    total = 0j
    for i in range(count):
        window = .5 - .5 * math.cos(2.0 * math.pi * i / max(1, count - 1))
        total += samples[(start + i) * channels] * window * cmath.exp(1j * omega * i)
    return abs(total)

def files(temp):
    return sorted(str(p.relative_to(temp)) for p in temp.rglob("*")
                  if p.is_file() and (p.name.startswith("decoded") or p.name.startswith("shared-analysis")))

evidence = {"status": "FAIL", "cycles": []}
booths = []
with (out / "service.log").open("w", encoding="utf-8") as log:
    service = subprocess.Popen([str(exe.with_name("node.exe")),
                                str(pathlib.Path(__file__).with_name("room-test-service.mjs").resolve())],
                               stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log,
                               creationflags=subprocess.CREATE_NO_WINDOW)
    try:
        url = json.loads(service.stdout.readline())["url"]
        room = None
        for name in ("a", "b"):
            booth = probe.Booth(name, out, exe, url, room, False, False)
            booths.append(booth)
            ready = probe.wait_for(lambda: (r if (r := report(booth))["recording"] and
                                             r["session"]["phase"] == "joined" else None), "joined")
            room = ready["session"]["room"]
        host, guest = booths
        probe.wait_for(lambda: all(report(b)["session"]["clockSynced"] for b in booths), "clock ready")
        base = probe.make_track(out / "base.wav", 24000, 6, 220)
        host.command(t="load", deck=0, source=str(base), preparation=prepared("Base", 120))
        probe.wait_for(lambda: all(deck(b)["identity"] == hashlib.sha256(base.read_bytes()).hexdigest() and
                                   deck(b)["ready"] for b in booths), "base ready")
        host.command(t="play", deck=0)
        probe.wait_for(lambda: all(deck(b)["nativePlaying"] for b in booths), "base playing")
        host.command(t="play", deck=0)
        probe.wait_for(lambda: all(not deck(b)["nativePlaying"] for b in booths), "base paused")
        guest_temp = pathlib.Path(report(guest)["temporaryDirectory"])
        baseline = files(guest_temp)
        accepted_before = report(guest)["recordingReport"]["acceptedFrames"]
        previous_counts = None
        for cycle in range(2):
            first = probe.make_track(out / f"first-{cycle}.wav", 24000, 9, 300 + cycle * 20)
            winner = probe.make_track(out / f"winner-{cycle}.wav", 24000, 5, 500 + cycle * 20)
            first_id = hashlib.sha256(first.read_bytes()).hexdigest()
            winner_id = hashlib.sha256(winner.read_bytes()).hexdigest()
            before = files(guest_temp)
            guest.batch(
                dict(t="hold-room-registration"),
                dict(t="load", deck=0, source=str(first), preparation=prepared(f"Superseded {cycle}", 120 + cycle)),
            )
            probe.wait_for(lambda: any(e["t"] == "track-registered" and e["identity"] == first_id
                                       for e in report(guest)["transferEvents"]), "first registration held")
            first_new = [name for name in files(guest_temp) if name not in before]
            assert len([name for name in first_new if name.startswith("decoded")]) == 1, first_new
            assert len([name for name in first_new if name.startswith("shared-analysis")]) == 1, first_new
            guest.command(t="load", deck=0, source=str(winner), preparation=prepared(f"Winner {cycle}", 132 + cycle))
            probe.wait_for(lambda: all(deck(b)["identity"] == winner_id and deck(b)["ready"] for b in booths),
                           "winning track ready on both booths")
            guest.command(t="release-room-registration")
            probe.wait_for(lambda: not any(name in files(guest_temp) for name in first_new),
                           "superseded registration files reclaimed", 10)
            after = files(guest_temp)
            accepted_after = report(guest)["recordingReport"]["acceptedFrames"]
            assert accepted_after > accepted_before, "recording stopped during supersession"
            assert report(guest)["recording"], "recording not active"
            assert deck(guest)["identity"] == winner_id and deck(host)["identity"] == winner_id
            assert all(name not in after for name in first_new)
            counts = {kind: sum(1 for name in after if name.startswith(kind))
                      for kind in ("decoded", "shared-analysis")}
            assert counts == {"decoded": 1, "shared-analysis": 1}, counts
            if previous_counts is not None:
                assert counts == previous_counts, f"file accumulation across cycles: {previous_counts} -> {counts}"
            previous_counts = counts
            evidence["cycles"].append({"cycle": cycle, "first": first_id, "winner": winner_id,
                "firstNewFiles": first_new, "afterFiles": after, "counts": counts,
                "recordingFrames": accepted_after, "guestDeck": deck(guest), "hostDeck": deck(host)})
        guest.command(t="play", deck=0)
        probe.wait_for(lambda: all(deck(b)["nativePlaying"] for b in booths), "winning track playing")
        time.sleep(1.0)
        for booth in booths:
            booth.command(t="finish-probe")
        for booth in booths:
            assert booth.process.wait(timeout=20) == 0
            final = booth.report()
            assert final["status"] == "CAPTURED" and not final["errors"]
            wav = out / (booth.name + ".wav")
            channels, rate, samples = read_float_wav(wav)
            frames = len(samples) // channels
            report = final["recordingReport"]
            peak = max((abs(v) for v in samples), default=0.0)
            rms = (sum(v * v for v in samples) / max(1, len(samples))) ** .5
            assert channels == 2 and rate > 0 and frames > 0
            assert peak > .01 and rms > .001, (peak, rms)
            assert report["acceptedFrames"] == report["writtenFrames"] == frames, (report, frames)
            assert report["droppedFrames"] == 0 and not report["sourceInterrupted"], report
            energies = {hz: tone_energy(samples, channels, rate, hz) for hz in (220, 320, 500, 520, 740)}
            assert energies[520] > 2.0 * max(energies[hz] for hz in (220, 320, 500, 740)), energies
            evidence.setdefault("finalWavs", {})[booth.name] = {
                "channels": channels, "rate": rate, "frames": frames, "writtenFrames": report["writtenFrames"],
                "acceptedFrames": report["acceptedFrames"],
                "peak": peak, "rms": rms, "droppedFrames": report["droppedFrames"],
                "toneEnergies": energies, "status": final["status"]}
        evidence.update(status="PASS", baseline=baseline)
    except Exception as error:
        evidence["error"] = repr(error)
        raise
    finally:
        for booth in booths:
            if booth.process.poll() is None:
                booth.process.terminate(); booth.process.wait(timeout=5)
        if service.poll() is None:
            service.stdin.close(); service.wait(timeout=8)
        (out / "result.json").write_text(json.dumps(evidence, indent=2), encoding="utf-8")
print(json.dumps({"status": evidence["status"], "cycles": evidence["cycles"]}, indent=2))
