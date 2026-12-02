"""Four owned decks consume resolved jog/release motion; no session clock or device."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import subprocess
import sys
import traceback
import numpy as np

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--exe', required=True, type=Path)
p.add_argument('--sampler', required=True, type=Path)
p.add_argument('--engine', required=True, type=Path)
p.add_argument('--rate', type=int, choices=[48000, 96000], default=48000)
p.add_argument('--out', required=True, type=Path)
p.add_argument('--placements', action='store_true', help='Exercise pending placement adoption rather than jog/release')
p.add_argument('--paused', action='store_true', help='Stop and resume four decks with native EQ tails')
p.add_argument('--mixed-pause', action='store_true', help='Two vinyl decks, two CDJ decks, with native raw-deck references')
a = p.parse_args()
if a.mixed_pause:
    a.paused = True
if a.paused:
    a.placements = True
exe, sampler, engine = [v.resolve(strict=True) for v in [a.exe, a.sampler, a.engine]]
sha = lambda path: hashlib.sha256(path.read_bytes()).hexdigest()
assert sha(engine) == 'b51973375012e3370bdcbfa638c4898dae86e36ec43b34300fbaad1d1e2f368f'
out = a.out.resolve()
out.mkdir(parents=True, exist_ok=False)
rows = []
result = dict(status='FAIL', rate=a.rate, exeSha256=sha(exe), samplerSha256=sha(sampler), engineSha256=sha(engine), rows=rows,
              placements=a.placements,
              paused=a.paused, mixedPause=a.mixed_pause,
              scope='Finite resolved motion/stage composition. Raw corrected sampler references share the extracted motion code; separate native differential matrices prove that extraction. No live IPC/scheduler/clock/device/backend admission.')


def run(name, command):
    process = subprocess.run(list(map(str, command)), capture_output=True, text=True, timeout=90)
    (out / (name + '.log')).write_text(process.stdout + '\n' + process.stderr, encoding='utf-8')
    assert process.returncode == 0, (name, process.returncode, process.stderr)


def planar(path, samples):
    np.asarray(samples.T, dtype='<f4').tofile(path)


def read(path):
    values = np.fromfile(path, dtype='<f4')
    assert values.size == frames * 2 and np.isfinite(values).all()
    return values.reshape(-1, 2)


def native(name, samples, processor, params):
    source = out / (name + '-input.f32')
    planar(source, samples)
    config = out / (name + '.json')
    config.write_text(json.dumps(dict(rate=rate, channels=2, frames=frames, block=128, input=str(source), processor=processor,
                                    events=[dict(frame=0, params=params)])), encoding='utf-8')
    destination = out / (name + '.f32')
    run(name, [engine, '--processor', config, destination])
    return read(destination)


try:
    rate, frames = a.rate, a.rate * 3
    sources = out / 'sources'
    sources.mkdir()
    if a.mixed_pause:
        result['scope'] = 'Four independent native raw render calls and separate native channel/limiter processors compose the reference. No driver or live backend.'
    t = np.arange(rate * 6, dtype=np.float64) / rate
    faders = [1, .75, .5, 0]
    cue = [1, 0, 0, 1]
    post, pre = [], []
    for deck, hand in enumerate([1, -1, 0, -.5]):
        samples = np.column_stack((.08 * np.sin(2 * np.pi * (220 + deck * 71) * t), .06 * np.cos(2 * np.pi * (337 + deck * 91) * t)))
        planar(sources / f'deck-{deck}.f32', samples)
        interleaved = out / f'deck-{deck}-interleaved.f32'
        np.asarray(samples, dtype='<f4').tofile(interleaved)
        start, end = (1, 1.233) if deck % 2 else (0, 0)
        raw = out / f'raw-{deck}'
        if a.placements:
            speed, late, immediate = [(1, 0, 0), (1.004, .1, 0), (1.2, .15, 1), (1.002, -.05, 0)][deck]
            if a.mixed_pause:
                cmd = [sys.executable, Path(__file__).with_name('native-deck-render-probe.py'), '--engine', engine,
                       '--source', interleaved, '--out', raw, '--output-rate', rate, '--track-rate', rate,
                       '--steady', '--rate', 1.2, '--placement-stop', '--placement-frame', 24576, '--resume-frame', 49152,
                       '--placement-rate', speed, '--placement-lateness', late]
                if immediate:
                    cmd.append('--placement-immediate')
                if deck in (1, 3):
                    cmd.extend(['--cdj-pause', '--loop-start', start, '--loop-end', end])
                run(f'raw-{deck}', cmd)
                corrected = read(raw / 'native.f32')
            else:
                run(f'raw-{deck}', [sampler, '--pause-placement' if a.paused else '--placement', raw, interleaved, rate, rate, 1.2, speed, late, immediate, int(deck % 2 != 0)])
                corrected = read(raw / 'corrected.f32')
        else:
            run(f'raw-{deck}', [sampler, '--consumer', raw, interleaved, rate, rate, hand, int(deck >= 2), start, end, 49152, 1.2, 24576, 0])
            corrected = read(raw / 'nudge-stereo.f32')
        params = dict(trim=.5, eqLo=0 if a.paused and deck==0 else .5, eqMidHi=.5, eqHi=.5, fader=faders[deck], fCurve=0, model=2, colorOn=0, eqIso=0, comp=0, filterMode=0)
        post.append(native(f'channel-{deck}', corrected, 'channel-strip', params))
        pre.append(read(out / f'channel-{deck}.f32.pre.f32'))
    summed = np.zeros((frames, 2), dtype=np.float32)
    selected = summed.copy()
    for deck in range(4):
        summed = np.asarray(summed.astype(np.float64) + post[deck], dtype=np.float32)
        if cue[deck]:
            selected = np.asarray(selected.astype(np.float64) + pre[deck], dtype=np.float32)
    angle = .3 * 1.5707963267948966
    phones = np.asarray(selected.astype(np.float64) * math.cos(angle), dtype=np.float32)
    phones = np.asarray(phones.astype(np.float64) + np.asarray(summed.astype(np.float64) * math.sin(angle), dtype=np.float32), dtype=np.float32)
    phones = np.asarray(phones.astype(np.float64) * .8, dtype=np.float32)
    limiter = dict(on=1, model=0)
    expected = dict(programme=native('programme-reference', summed, 'master-limiter', limiter),
                    phones=native('phones-reference', phones, 'master-limiter', limiter))
    expected['mains'] = np.asarray(expected['programme'].astype(np.float64) * .7, dtype=np.float32)
    controls = out / 'controls.txt'
    controls.write_text(' '.join(map(str, [0, *sum([[.5, 0 if a.paused and deck==0 else .5, .5, .5, fader, 0] for deck,fader in enumerate(faders)], []), .7, .8, .3, *cue])) + '\n', encoding='utf-8')
    first = None
    for name, pattern in [('normal', '480'), ('mixed', '1,127,480,960,8192')]:
        destination = out / name
        option='--callback-mixed-pause-programme' if a.mixed_pause else '--callback-paused-programme' if a.paused else '--callback-placement-programme' if a.placements else '--callback-motion-programme'
        run(name, [exe, option, sources, destination, rate, frames, controls, pattern])
        metrics = json.loads((destination / 'metrics.json').read_text(encoding='utf-8'))
        assert metrics['status'] == 'PASS' and metrics['frames'] == metrics['deliveredFrame'] == frames
        assert metrics['renderedFrame'] == frames and metrics['bufferedFrames'] == 0
        for bus, reference in expected.items():
            path = destination / (bus + '.f32')
            actual = read(path)
            error = float(np.max(np.abs(actual.astype(np.float64) - reference.astype(np.float64))))
            assert error <= 1e-6, (name, bus, error)
            assert np.max(np.abs(actual)) > .001
            if first is not None:
                assert path.read_bytes() == (first / (bus + '.f32')).read_bytes(), 'Callback packing changed resolved motion'
            rows.append(dict(pattern=name, bus=bus, maxAbsoluteError=error, sha256=sha(path), status='PASS'))
        first = destination
    result.update(status='PASS', comparisons=len(rows), hardwareCallbackAdmitted=False)
except Exception as error:
    result.update(error=repr(error), traceback=traceback.format_exc())
finally:
    (out / 'result.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
if result['status'] != 'PASS':
    raise SystemExit(result.get('traceback', 'FAIL'))
print('PASS six resolved-motion bus comparisons', rate, flush=True)
