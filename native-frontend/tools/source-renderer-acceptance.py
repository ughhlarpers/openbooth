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
         pcm=pcm("cr\u00e9neau-stereo.f32", [.375]*4096, [-.25]*4096)),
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
shared = out / "concurrent-crÃƒÂ©neau.f32"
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


# Cover classic stretch and semitone shifts through the end of the source,
# separately from the direct path.
classic = []
for name in ("mt-classic", "key-seven"):
    item = compare(name, (args.goldens / (name+".json")).resolve(), args.goldens / (name+".f32"))
    classic.append(item)
    print(item, flush=True)
# Independently render additional source-end cases through the native entry.
for source_hz, speed, semis, loop in (
    (24000, 1.2, 0, False), (44100, .82, 0, False),
    (48000, 1., -5, False), (48000, 1.15, 4, True),
):
    name = f"classic-{source_hz}-{speed}-{semis}-{int(loop)}"
    count = round(.32*source_hz)
    stereo = pcm(name+"-input.f32",
                 [.21*math.sin(2*math.pi*290*(-.0007+i/source_hz)) for i in range(count)],
                 [.13*math.cos(2*math.pi*471*(.0002+i/source_hz)) for i in range(count)])
    commands = [event(0, "alloc", id=1, frames=count, rate=source_hz),
                event(0, "mt", on=True, studio=False),
                event(0, "key", semis=semis),
                event(0, "transport", pos=0, rate=speed, playing=True, at_ns=0)]
    if loop:
        commands.insert(2, event(0, "loop", active=True, startSec=.19, endSec=.32))
    cfg=config_file(name, dict(rate=48000, channels=2, frames=24576, block=128,
                     records=[dict(id=1, rate=source_hz, frames=count, channels=2, pcm=stereo)],
                     events=commands))
    ground=out/(name+"-reference.f32")
    run(native, cfg, ground)
    item=compare(name, cfg, ground)
    classic.append(item)
    print(item, flush=True)

# Exercise the new desktop mix path with independently processed native
# strips and limiter. Its controls use the same 128-frame event grid.
mix_frames = 2048
mix_records = []
mix_events = []
strip_events = [[] for _ in range(4)]
parameter_names = ("trim", "low", "mid", "high", "fader", "curve")
for deck in range(4):
    tone = 220 + 110 * deck
    left = [.6 * math.sin(i * 2 * math.pi * tone / 48000) for i in range(mix_frames)]
    right = [.4 * math.cos(i * 2 * math.pi * (tone + 81) / 48000) for i in range(mix_frames)]
    track = pcm(f"stage-source-{deck}.f32", left, right)
    record = dict(id=deck+1, rate=48000, frames=mix_frames, channels=2, pcm=track)
    mix_records.append(record)
    mix_events += [
        event(deck, "alloc", id=record["id"], frames=mix_frames, rate=48000),
        event(deck, "transport", pos=0, rate=1, playing=True, at_ns=0),
    ]
for at, settings in [
    (0, [(.95, .5, .5, .5, 1, 0)] * 4),
    (512, [(.55, .12, .7, .3, .42, .1), (.65, .5, .35, .8, 1, .5),
           (.5, .15, .2, .8, 0, 0), (.5, .5, .5, .5, 1, 0)]),
    (1024, [(.5, .5, .5, .5, 0, 0)] * 4),
]:
    for deck, values in enumerate(settings):
        mix_events.append(event(deck, "strip", frame=at, **dict(zip(parameter_names, values))))
        native_params = dict(zip(("trim", "eqLo", "eqMidHi", "eqHi", "fader", "fCurve"), values),
                             model=2, colorOn=0, eqIso=0, comp=0, filterMode=0)
        strip_events[deck].append(dict(frame=at, params=native_params))


def processor(label, path, kind, commands):
    cfg = config_file(label, dict(rate=48000, channels=2, frames=mix_frames, block=128,
                                 input=path, processor=kind, events=commands))
    dest = out / (label + ".f32")
    completed = subprocess.run([str(native), "--processor", str(cfg), str(dest)],
                               capture_output=True, text=True, timeout=30)
    assert completed.returncode == 0, (label, completed.stderr)
    return dest


strips = [floats(processor(f"stage-strip-{deck}", record["pcm"], "channel-strip", strip_events[deck]))
          for deck, record in enumerate(mix_records)]
summed = array("f", [0.] * (2 * mix_frames))
for strip in strips:
    for i, value in enumerate(strip):
        summed[i] += value
assert max(map(abs, summed)) > 1
mixed_input = pcm("stage-sum.f32", summed[::2], summed[1::2])
limited = processor("stage-limited", mixed_input, "master-limiter",
                    [dict(frame=0, params=dict(on=1, model=0))])
mix_config = dict(rate=48000, channels=2, frames=mix_frames, block=128, mix="programme",
                  records=mix_records, events=mix_events)
mix_comparison = compare("stage-programme", config_file("stage-programme", mix_config), limited)
assert mix_comparison["maxError"] <= 1e-6 and max(map(abs, floats(limited))) <= 1.0
# The final partial quantum must publish exactly the requested number of frames.
tail = out / "stage-tail.f32"
run(candidate, config_file("stage-tail", mix_config | {"frames": mix_frames - 27}), tail)
assert tail.read_bytes() == (out / "stage-programme-candidate.f32").read_bytes()[:(mix_frames - 27) * 8]
# Vary callback requests independently of the 128-frame render quanta.
# The fixture changes controls inside requests and ends mid-quantum.
callback_sizes = (1, 127, 128, 129, 480, 960, 8192)
for count in callback_sizes:
    path = out / f"stage-callback-{count}.f32"
    options = mix_config | {"frames": mix_frames - 27, "callbackFrames": count}
    run(candidate, config_file(f"stage-callback-{count}", options), path)
    assert path.read_bytes() == tail.read_bytes(), count
for label, cfg, expected in [
    ("stage-misaligned", mix_config | {"events": mix_events+[event(0, "strip", frame=1025)]},
     "block boundary"),
    ("stage-invalid-callback", mix_config | {"callbackFrames": 8193}, "finite render limits"),
    ("stage-invalid-fader", mix_config | {"events": mix_events+[event(0, "strip", frame=1152,
       trim=.5, low=.5, mid=.5, high=.5, fader=1.01, curve=0)]}, "finite render limits"),
]:
    dest = out / (label + ".f32")
    run(candidate, config_file(label, cfg), dest, expected)
    assert not dest.exists()
    failures.append(label)

status = "PASS" if all(row["byteExact"] for row in [*rows, *classic]) else "FAIL"
pitch_status = "PASS" if all(row["byteExact"] for row in classic) else "FAIL"
report = dict(status=status, comparisons=rows, classicPitchParity=pitch_status,
              classicPitchObservations=classic, rejected=failures, sampleExactSplit=True,
              exclusivePublication=True, programme=mix_comparison, programmeTailFrames=mix_frames - 27, callbackSizes=callback_sizes,
              nativeSHA256=expected_native, candidateSHA256=hashlib.sha256(candidate.read_bytes()).hexdigest(),
              scope="Finite offline render. No device callback, live studio pitch or network validation.")
(out / "result.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
assert status == "PASS", [row for row in [*rows, *classic] if not row["byteExact"]]
