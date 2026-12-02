"""Finite callback packing continuity and wall-time observations. Never opens devices."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import subprocess
import time
import traceback
import numpy as np

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--exe', type=Path, required=True)
p.add_argument('--out', type=Path, required=True)
p.add_argument('--short', action='store_true', help='Use short bend cases; omit long timing observations')
a = p.parse_args()
exe = a.exe.resolve(strict=True)
out = a.out.resolve()
out.mkdir(parents=True, exist_ok=False)
sha = lambda path: hashlib.sha256(path.read_bytes()).hexdigest()
rows = []
result = dict(status='FAIL', scope='Finite existing stage plus callback packing. Delivered frames are not DAC/session time. Unprioritized wall measurements are not device callback admission.',
              exeSha256=sha(exe), short=a.short, rows=rows, hardwareCallbackAdmitted=False)


def fixtures(folder, rate, count):
    sources = folder / 'sources'
    sources.mkdir(parents=True)
    t = np.arange(count, dtype=np.float64) / rate
    for d in range(4):
        # Distinct stereo, nonzero DC and nonperiodic sparse transients.
        left = .13 * np.sin(2 * np.pi * (220 + d * 71) * t) + .03
        right = .09 * np.cos(2 * np.pi * (337 + d * 91) * t) - .02
        left[::997 + d * 11] += .18
        right[::701 + d * 17] -= .12
        np.concatenate((left, right)).astype('<f4').tofile(sources / f'deck-{d}.f32')
    controls = folder / 'controls.txt'
    events = []
    for index, frame in enumerate([0, 2048, 4096, 6144]):
        channels = [[.5, .5, .5, .5, .8, 0] for _ in range(4)]
        channels[index][1:5] = [.3, .7, .4, .2]
        local = [.7, .8, [.0, .25, .75, 1.][index], 1, 0, 1, 0]
        events.append(' '.join(map(str, [frame, *sum(channels, []), *local])))
    controls.write_text('\n'.join(events) + '\n', encoding='utf-8')
    return sources, controls


def run(name, sources, controls, rate, frames, bend, pattern=None):
    destination = out / name
    mode = '--bend-programme' if bend else '--programme'
    if pattern is not None:
        mode = '--callback-bend-programme' if bend else '--callback-programme'
    command = [str(exe), mode, str(sources), str(destination), str(rate), str(frames), str(controls)]
    if pattern is not None:
        command.append(','.join(map(str, pattern)))
    start = time.monotonic()
    process = subprocess.run(command, capture_output=True, text=True, timeout=120)
    (out / (name + '.log')).write_text(process.stdout + '\n' + process.stderr, encoding='utf-8')
    assert process.returncode == 0, (name, process.returncode, process.stderr)
    metrics = json.loads((destination / 'metrics.json').read_text(encoding='utf-8'))
    assert metrics['status'] == 'PASS' and metrics['frames'] == frames
    assert metrics['blocks'] == (frames + 127) // 128
    assert all(math.isfinite(metrics[k]) and metrics[k] >= 0 for k in ['totalProcessingMs', 'maxQuantumMs', 'callbackTotalMs', 'callbackMaxMs'])
    row = dict(name=name, rate=rate, frames=frames, bend=bend, pattern=pattern, elapsedSeconds=time.monotonic() - start, metrics=metrics)
    rows.append(row)
    if pattern is not None:
        delivered = previous_rendered = calls = overs = 0
        ratios = []
        for text in (destination / 'callbacks.jsonl').read_text(encoding='utf-8').splitlines():
            state = json.loads(text)
            count = min(pattern[calls % len(pattern)], frames - delivered)
            assert state['startDeliveredFrame'] == delivered and state['count'] == count
            delivered += count
            assert state['deliveredFrame'] == delivered
            assert state['renderedFrame'] == ((delivered + 127) // 128) * 128
            assert state['renderedFrame'] >= previous_rendered
            assert state['bufferedFrames'] == state['renderedFrame'] - delivered < 128
            ms = state['processingMs']
            assert math.isfinite(ms) and ms >= 0
            ratio = ms / (1000 * count / rate)
            ratios.append(ratio)
            overs += ratio > 1
            previous_rendered = state['renderedFrame']
            calls += 1
        assert delivered == frames and calls == metrics['callbackCalls']
        assert overs == metrics['callbackOverNominal']
        assert metrics['renderedFrame'] == previous_rendered and metrics['deliveredFrame'] == delivered
        row['callbackMaxNominalRatio'] = max(ratios)
        row['callbackP99NominalRatio'] = float(np.quantile(ratios, .99))
    return destination, row


def compare(actual, reference, frames, row):
    hashes = {}
    for bus in ['programme', 'mains', 'phones']:
        path = actual / (bus + '.f32')
        data = path.read_bytes()
        assert len(data) == frames * 8 and data == (reference / (bus + '.f32')).read_bytes()[:frames * 8], (row['name'], bus)
        assert np.isfinite(np.frombuffer(data, dtype='<f4')).all()
        hashes[bus] = sha(path)
    row.update(status='PASS', busSha256=hashes, allThreeBusesBitExact=True)
    print('PASS', row['name'], flush=True)


try:
    patterns = [[1], [127], [480], [960], [8192], [1, 7, 127, 128, 129, 256, 441, 480, 512, 960, 1024, 4096, 8192]]
    for rate, frames in [(48000, 8193), (96000, 8191)]:
        sources, controls = fixtures(out / f'input-{rate}', rate, 16384)
        reference, _ = run(f'reference-{rate}', sources, controls, rate, ((frames + 127) // 128) * 128, False)
        for index, pattern in enumerate(patterns):
            destination, row = run(f'packing-{rate}-{index}', sources, controls, rate, frames, False, pattern)
            compare(destination, reference, frames, row)
    for rate in [48000, 96000]:
        frames = 8193 if a.short else rate * 3
        sources, controls = fixtures(out / f'bend-input-{rate}', rate, rate * 6)
        reference, _ = run(f'bend-reference-{rate}', sources, controls, rate, ((frames + 127) // 128) * 128, True)
        for count in [480, 960]:
            destination, row = run(f'four-bend-{rate}-{count}', sources, controls, rate, frames, True, [count])
            compare(destination, reference, frames, row)
    result['status'] = 'PASS'
    result['audioComparisons'] = sum(row.get('allThreeBusesBitExact', False) * 3 for row in rows)
    result['timingStatus'] = 'OBSERVATIONS_ONLY_NOT_ADMITTED'
except Exception as error:
    result.update(error=repr(error), traceback=traceback.format_exc())
finally:
    (out / 'result.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
if result['status'] != 'PASS':
    raise SystemExit(result.get('traceback', 'FAIL'))
