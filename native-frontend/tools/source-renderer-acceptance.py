"""Compare the compiled finite renderer with an offline native baseline."""
import argparse
from array import array
import hashlib
import json
import math
from pathlib import Path
import subprocess

parser = argparse.ArgumentParser()
parser.add_argument("--exe", required=True, type=Path)
parser.add_argument("--native", required=True, type=Path)
parser.add_argument("--goldens", required=True, type=Path)
parser.add_argument("--out", required=True, type=Path)
args = parser.parse_args()
out = args.out.resolve()
out.mkdir(parents=True, exist_ok=False)
candidate = args.exe.resolve(strict=True)
native = args.native.resolve(strict=True)
expected_native = "b51973375012e3370bdcbfa638c4898dae86e36ec43b34300fbaad1d1e2f368f"
assert hashlib.sha256(native.read_bytes()).hexdigest() == expected_native


def run(exe, config, dest, error=None):
    result = subprocess.run([str(exe), "--offline", str(config), str(dest)],
                            capture_output=True, text=True, timeout=30)
    if error is None:
        assert result.returncode == 0, (exe.name, config.name, result.stderr)
    else:
        assert result.returncode != 0 and error in result.stderr, result.stderr


def floats(file):
    result = array("f")
    result.frombytes(file.read_bytes())
    return result


def config_file(name, data):
    path = out / (name + ".json")
    path.write_text(json.dumps(data), encoding="utf-8")
    return path


def compare(name, config, reference):
    dest = out / (name + "-candidate.f32")
    run(candidate, config, dest)
    x, y = floats(dest), floats(reference)
    assert len(x) == len(y) == 2 * json.loads(config.read_text())["frames"]
    assert all(math.isfinite(v) for v in x)
    errors = [abs(a-b) for a, b in zip(x, y)]
    first_difference = next((i//2 for i, value in enumerate(errors) if value > 1e-6), None)
    return dict(name=name, frames=len(x)//2, byteExact=dest.read_bytes()==reference.read_bytes(),
                firstDifferenceFrame=first_difference,
                maxError=max(errors), rmsError=math.sqrt(sum(e*e for e in errors)/len(errors)))


def event(deck, kind, frame=0, **fields):
    return dict(frame=frame, cmd=dict(t=kind, deck=deck, **fields))


def pcm(name, left, right=None):
    f = out / name
    channels = [left] if right is None else [left, right]
    with f.open("wb") as output:
        for channel in channels:
            output.write(array("f", channel).tobytes())
    return str(f)


rows = []
for name in ("unity", "half-gain", "half-rate", "rate-1.1", "reverse", "loop",
             "seek-at-4096"):
    config = args.goldens / (name+".json")
    rows.append(compare(name, config.resolve(), args.goldens / (name+".f32")))
    print(rows[-1], flush=True)

records = [
    dict(id=1, rate=48000, frames=4096, channels=2,
         pcm=pcm("crÃƒÂ©neau-stereo.f32", [.375]*4096, [-.25]*4096)),
    dict(id=2, rate=24000, frames=4096, channels=1,
         pcm=pcm("mono.f32", [.25]*4096)),
]
events = []
for deck in range(4):
    record = records[deck % 2]
    events.extend([event(deck, "alloc", id=record["id"], frames=record["frames"], rate=record["rate"]),
                   event(deck, "gain", value=.5),
                   event(deck, "mt", on=True, studio=True),
                   event(deck, "transport", pos=0, rate=1, playing=True, at_ns=0)])
data = dict(rate=48000, channels=2, frames=1024, block=128, records=records, events=events)
four = config_file("four-deck-studio-unity", data)
reference_file = out / "four-deck-native.f32"
run(native, four, reference_file)
rows.append(compare("four-deck-studio-unity", four, reference_file))
print(rows[-1], flush=True)

# Exercise a frame between render blocks, with a non-multiple output length.
# This case validates the source command contract rather than a timing claim
# about the legacy offline engine's sub-block command handling.
changes = data | {"frames": 257, "events": [
    event(0, "alloc", id=1, frames=4096, rate=48000),
    event(0, "transport", pos=0, rate=1, playing=True, at_ns=0),
    event(0, "gain", frame=61, value=.5),
    event(0, "alloc", frame=193, id=2, frames=4096, rate=24000),
    event(0, "transport", frame=193, pos=0, rate=1, playing=True,
          at_ns=round(193*1e9/48000)),
]}
output = out / "split-and-replace.f32"
run(candidate, config_file("split-and-replace", changes), output)
samples = floats(output)
assert len(samples) == 257*2
assert samples[:61*2] == array("f", [.375, -.25]*61)
assert samples[61*2:193*2] == array("f", [.1875, -.125]*(193-61))
assert samples[193*2:] == array("f", [.25, .25]*(257-193))

failures = []
for name, config, expected in [
    ("unknown-command", data | {"events": events+[event(0,"unknown")]}, "Unsupported"),
    ("wrong-deadline", data | {"events": events+[event(0,"transport",frame=128,pos=0,rate=1,playing=True,at_ns=1)]}, "resolved frame"),
    ("bad-dimensions", data | {"frames": 0}, "finite render limits"),
    ("studio-pitched", json.loads((args.goldens/"mt-studio.json").read_text()), "Studio stretch"),
]:
    dest = out / (name + ".f32")
    run(candidate, config_file(name, config), dest, expected)
    assert not dest.exists()
    failures.append(name)
safe = out / "existing.f32"
safe.write_bytes(b"preserve")
run(candidate, four, safe, "Output exists")
assert safe.read_bytes() == b"preserve"
failures.append("existing-output")

# Same-name jobs must publish exactly one complete result. Exercise a
# Unicode command-line path and compare it to the already verified PCM.
shared = out / "concurrent-créneau.f32"
children = [subprocess.Popen([str(candidate), "--offline", str(four), str(shared)],
                             stdout=subprocess.PIPE, stderr=subprocess.PIPE) for _ in range(2)]
try:
    for child in children:
        child.communicate(timeout=30)
    assert sorted(child.returncode for child in children) == [0, 1]
    assert shared.read_bytes() == reference_file.read_bytes()
finally:
    for child in children:
        if child.poll() is None:
            child.kill()
            child.wait(timeout=5)


# Classic pitch is usable for research and its known differences are kept as
# explicit partial reference results, outside the admitted exact comparisons.
classic = []
for name in ("mt-classic", "key-seven"):
    item = compare(name, (args.goldens / (name+".json")).resolve(), args.goldens / (name+".f32"))
    assert item["firstDifferenceFrame"] is None or item["firstDifferenceFrame"] >= 28000, item
    classic.append(item)
    print(item, flush=True)
status = "PASS" if all(row["byteExact"] for row in rows) else "FAIL"
pitch_status = "PASS" if all(row["byteExact"] for row in classic) else "PARTIAL"
report = dict(status=status, comparisons=rows, classicPitchParity=pitch_status,
              classicPitchObservations=classic, rejected=failures, sampleExactSplit=True,
              exclusivePublication=True,
              nativeSHA256=expected_native, candidateSHA256=hashlib.sha256(candidate.read_bytes()).hexdigest(),
              scope="Finite offline render. No device callback, live studio pitch or network validation.")
(out / "result.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
assert status == "PASS", rows
