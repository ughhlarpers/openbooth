"""Existing editable four-deck stage vs native finite channel/limiter processors. No devices."""
import argparse
import array
import hashlib
import json
import math
from pathlib import Path
import struct
import subprocess
import traceback
import numpy as np

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--exe', required=True, type=Path)
p.add_argument('--engine', required=True, type=Path)
p.add_argument('--out', required=True, type=Path)
a = p.parse_args()
exe, engine = a.exe.resolve(strict=True), a.engine.resolve(strict=True)
sha = lambda path: hashlib.sha256(path.read_bytes()).hexdigest()
assert sha(engine) == 'b51973375012e3370bdcbfa638c4898dae86e36ec43b34300fbaad1d1e2f368f'
out = a.out.resolve()
out.mkdir(parents=True, exist_ok=False)
rows = []
stage_runs = []
result = {'status': 'FAIL', 'scope': 'Finite owned four-deck sampler/channel/routing/limiter composition. Native per-processor references plus independently composed graph; not a full live graph, FX/studio/device/scheduler/CUE-listening/WAN admission',
          'executableSha256': sha(exe), 'engineSha256': sha(engine), 'rows': rows, 'stageRuns': stage_runs, 'tolerance': 1e-6}
f32 = lambda value: struct.unpack('<f', struct.pack('<f', value))[0]


def save(path, left, right):
    path.write_bytes(array.array('f', [*left, *right]).tobytes())


def read(path, frames):
    data = array.array('f')
    data.frombytes(path.read_bytes())
    assert len(data) == frames * 2 and all(math.isfinite(v) for v in data)
    return data


def run(name, command):
    process = subprocess.run(list(map(str, command)), capture_output=True, text=True, timeout=30)
    (out / (name + '.log')).write_text(process.stdout + '\n' + process.stderr, encoding='utf-8')
    assert process.returncode == 0, (name, process.returncode, process.stderr)


def native(folder, name, rate, frames, source, processor, events):
    config = folder / (name + '.json')
    config.write_text(json.dumps({'rate': rate, 'channels': 2, 'frames': frames, 'block': 128,
                                 'input': str(source), 'processor': processor, 'events': events}), encoding='utf-8')
    output = folder / (name + '.f32')
    run(folder.name + '-' + name, [engine, '--processor', config, output])
    return output


def compare(name, actual_path, expected, frames):
    actual = read(actual_path, frames)
    assert len(expected) == len(actual)
    error = max(abs(x - y) for x, y in zip(actual, expected))
    row = {'case': name, 'frames': frames, 'maxAbsoluteError': error, 'bitExact': actual == expected,
           'sha256': sha(actual_path), 'status': 'PASS' if error <= 1e-6 else 'FAIL'}
    rows.append(row)
    assert error <= 1e-6, row
    return actual


def metrics(folder, frames):
    data = json.loads((folder / 'metrics.json').read_text(encoding='utf-8'))
    assert data['status'] == 'PASS' and data['frames'] == frames and data['quantum'] == 128 and data['blocks'] == frames // 128
    assert all(math.isfinite(data[k]) and data[k] >= 0 for k in ('totalProcessingMs', 'maxQuantumMs'))
    assert 0 <= data['blocksOverNominalPeriod'] <= data['blocks']
    stage_runs.append(data)


try:
    frames = 8192
    for rate in [44100, 48000, 96000]:
        # Standard limiter including stereo linkage, release after overload and
        # the preserved soft rail when its gain-reduction switch is disabled.
        for kind in ['quiet', 'overload', 'release', 'off']:
            folder = out / f'limiter-{rate}-{kind}'
            folder.mkdir()
            amp = .2 if kind == 'quiet' else 2.5
            left = [amp * math.sin(i * 2 * math.pi * 440 / rate) for i in range(frames)]
            right = [.35 * math.cos(i * 2 * math.pi * 660 / rate) for i in range(frames)]
            if kind == 'release':
                left = [2. if i < 2048 else .15 for i in range(frames)]
                right = [-.8 if i < 2048 else -.1 for i in range(frames)]
            source = folder / 'input.f32'
            save(source, left, right)
            reference = native(folder, 'reference', rate, frames, source, 'master-limiter',
                               [{'frame': 0, 'params': {'on': int(kind != 'off'), 'model': 0}}])
            candidate = folder / 'editable.f32'
            run(folder.name, [exe, '--limiter', source, candidate, rate, frames, int(kind != 'off')])
            compare(folder.name, candidate, read(reference, frames), frames)
        programmes = {}
        for kind in ['neutral', 'closed-cue', 'local-muted', 'overload-master-monitor', 'dynamic']:
            folder = out / f'booth-{rate}-{kind}'
            folder.mkdir()
            sources = folder / 'sources'
            sources.mkdir()
            scale = 10 if kind == 'overload-master-monitor' else 1
            for d in range(4):
                left = [scale * (.08 * math.sin(i * 2 * math.pi * (220 + d * 110) / rate)
                                 + .015 * math.cos(i * 2 * math.pi * 83 / rate)) for i in range(frames)]
                right = [scale * (-.07 * math.cos(i * 2 * math.pi * (310 + d * 130) / rate)
                                  + .011 * math.sin(i * 2 * math.pi * 97 / rate)) for i in range(frames)]
                save(sources / f'deck-{d}.f32', left, right)
            initial = [[.5, .5, .5, .5, 1, 0] for _ in range(4)]
            if kind == 'closed-cue':
                for channel in initial:
                    channel[4] = 0
            if kind == 'overload-master-monitor':
                for channel in initial:
                    channel[0] = 1
            local = [0 if kind == 'local-muted' else .7, .8, 0, 0, 1, 0, 0]
            if kind == 'overload-master-monitor':
                local = [.7, .1, 1, 0, 0, 0, 0]
            events = [(0, initial, local)]
            if kind == 'dynamic':
                for at, parameters, monitor in [
                    (2048, [.8, .05, .9, .2, .1, .7], [.3, .7, .5, 1, 0, 1, 0]),
                    (4096, [.1, .9, .2, .8, 1, 0], [1, .4, 1, 0, 0, 0, 0]),
                    (6144, [.5, .5, .5, .5, 0, 1], [.6, .8, 0, 0, 1, 0, 1])]:
                    channels = [list(channel) for channel in initial]
                    channels[0] = parameters
                    channels[2][4] = parameters[4]
                    events.append((at, channels, monitor))
            controls = folder / 'controls.txt'
            controls.write_text('\n'.join(' '.join(map(str, [at, *(v for channel in channels for v in channel), *monitor]))
                                          for at, channels, monitor in events) + '\n', encoding='utf-8')
            candidate = folder / 'editable'
            run(folder.name, [exe, '--programme', sources, candidate, rate, frames, controls])
            metrics(candidate, frames)
            channel_outputs, pre_faders = [], []
            for d in range(4):
                channel_events = [{'frame': at, 'params': dict(zip(['trim', 'eqLo', 'eqMidHi', 'eqHi', 'fader', 'fCurve'], channels[d]),
                                                               model=2, colorOn=0, eqIso=0, comp=0, filterMode=0)} for at, channels, _ in events]
                post = native(folder, f'channel-{d}', rate, frames, sources / f'deck-{d}.f32', 'channel-strip', channel_events)
                channel_outputs.append(read(post, frames))
                pre_faders.append(read(Path(str(post) + '.pre.f32'), frames))
            summed, phones = [], []
            monitors, event_index = [], 0
            for i in range(frames):
                while event_index + 1 < len(events) and events[event_index + 1][0] <= i:
                    event_index += 1
                monitor = events[event_index][2]
                monitors.append(monitor)
                angle = monitor[2] * math.pi / 2
                for c in range(2):
                    value = cue = 0.
                    for d in range(4):
                        value = f32(value + channel_outputs[d][i * 2 + c])
                        if monitor[d + 3]:
                            cue = f32(cue + pre_faders[d][i * 2 + c])
                    summed.append(value)
                    blend = f32(f32(cue * math.cos(angle)) + f32(value * math.sin(angle)))
                    phones.append(f32(blend * monitor[1]))
            sum_input, phones_input = folder / 'sum-input.f32', folder / 'phones-input.f32'
            save(sum_input, summed[::2], summed[1::2])
            save(phones_input, phones[::2], phones[1::2])
            limiter_event = [{'frame': 0, 'params': {'on': 1, 'model': 0}}]
            programme_ref = read(native(folder, 'programme-reference', rate, frames, sum_input, 'master-limiter', limiter_event), frames)
            phones_ref = read(native(folder, 'phones-reference', rate, frames, phones_input, 'master-limiter', limiter_event), frames)
            expected_mains = [f32(value * monitors[i // 2][0]) for i, value in enumerate(programme_ref)]
            programme_data = compare(folder.name + '-programme', candidate / 'programme.f32', programme_ref, frames)
            mains_data = compare(folder.name + '-mains', candidate / 'mains.f32', expected_mains, frames)
            phones_data = compare(folder.name + '-phones', candidate / 'phones.f32', phones_ref, frames)
            if kind == 'closed-cue':
                assert max(map(abs, programme_data)) == max(map(abs, mains_data)) == 0
                assert max(map(abs, phones_data)) > .01
            if kind == 'local-muted':
                assert programme_data == programmes['neutral'] and max(map(abs, mains_data)) == 0
            if kind == 'overload-master-monitor':
                assert max(map(abs, phones_data)) > .12, 'Fixture does not distinguish pre-limiter master monitoring'
            programmes[kind] = programme_data
            print('PASS', folder.name, flush=True)
    # Exercise the corrected sampler THROUGH ownership, channel strips, both
    # limiter paths and private CUE, rather than fixing only a captured output.
    for rate in (44100, 48000):
        frames = 128 * (rate * 3 // 128)
        folder = out / f'corrected-bend-{rate}'
        folder.mkdir()
        sources = folder / 'sources'
        sources.mkdir()
        for d in range(4):
            left = [.4 + .02 * math.sin(i * 2 * math.pi * 440 / rate) if d == 0 else 0 for i in range(rate * 6)]
            right = [-.25 + .02 * math.sin(i * 2 * math.pi * 660 / rate) if d == 0 else 0 for i in range(rate * 6)]
            save(sources / f'deck-{d}.f32', left, right)
        channels = [[.5, .5, .5, .5, int(d == 0), 0] for d in range(4)]
        controls = folder / 'controls.txt'
        controls.write_text(' '.join(map(str, [0, *(v for channel in channels for v in channel), .7, 1, 0, 1, 0, 0, 0])) + '\n', encoding='utf-8')
        candidate = folder / 'editable'
        run(folder.name, [exe, '--bend-programme', sources, candidate, rate, frames, controls])
        metrics(candidate, frames)
        programme = read(candidate / 'programme.f32', frames)
        assert programme == read(candidate / 'phones.f32', frames), 'Corrected programme/private CUE diverge'
        mains = read(candidate / 'mains.f32', frames)
        assert all(a == f32(b * .7) for a, b in zip(mains, programme))
        samples = np.asarray(programme, dtype=np.float64).reshape(-1, 2)[rate:]
        means = samples.mean(axis=0)
        frequencies = np.fft.rfftfreq(1 << 20, 1 / rate)
        band = (frequencies > 350) & (frequencies < 800)
        peaks = []
        for c in range(2):
            spectrum = np.abs(np.fft.rfft((samples[:, c] - means[c]) * np.hanning(len(samples)), 1 << 20))
            peaks.append(float(frequencies[band][np.argmax(spectrum[band])]))
        assert max(abs(got - target) for got, target in zip(peaks, (440, 660))) < 4
        assert max(abs(got - target) for got, target in zip(means, (.4, -.25))) < .0005
        rows.append({'case': folder.name, 'status': 'PASS', 'frames': frames, 'frequencyHz': peaks,
                     'meanOutput': means.tolist(), 'programmeEqualsPrivateCue': True,
                     'sha256': sha(candidate / 'programme.f32')})
        print('PASS', folder.name, peaks, flush=True)
    for rate in (48000, 96000):
        frames = 128 * (rate * 3 // 128)
        folder = out / f'four-active-bend-{rate}'
        folder.mkdir()
        sources = folder / 'sources'
        sources.mkdir()
        for d in range(4):
            left = [.15 * math.sin(i * 2 * math.pi * (220 + d * 110) / rate) for i in range(rate * 6)]
            right = [.11 * math.sin(i * 2 * math.pi * (370 + d * 150) / rate) for i in range(rate * 6)]
            save(sources / f'deck-{d}.f32', left, right)
        controls = folder / 'controls.txt'
        controls.write_text(' '.join(map(str, [0, *([.5, .5, .5, .5, 1, 0] * 4), .7, .8, .5, 1, 0, 0, 0])) + '\n', encoding='utf-8')
        candidate = folder / 'editable'
        run(folder.name, [exe, '--bend-programme', sources, candidate, rate, frames, controls])
        metrics(candidate, frames)
        stage_runs[-1]['fourActiveNonquietBendDecks'] = True
        for bus in ('programme', 'mains', 'phones'):
            data = read(candidate / (bus + '.f32'), frames)
            assert .001 < max(map(abs, data)) <= 1
        rows.append({'case': folder.name, 'status': 'PASS_FUNCTIONAL', 'frames': frames,
                     'blocksOverNominalPeriod': stage_runs[-1]['blocksOverNominalPeriod'],
                     'sha256': sha(candidate / 'programme.f32')})
        print('OBSERVED', folder.name, stage_runs[-1]['blocksOverNominalPeriod'], 'over-budget blocks', flush=True)
    assert sha(exe) == result['executableSha256'] and sha(engine) == result['engineSha256']
    result['functionalStatus'] = 'PASS'
    result['timingStatus'] = 'PARTIAL' if any(r['blocksOverNominalPeriod'] for r in stage_runs) else 'PASS_MEASURED_ONLY'
    result['hardwareCallbackAdmitted'] = False
    result['status'] = 'PARTIAL' if result['timingStatus'] == 'PARTIAL' else 'PASS'
except Exception:
    result['errorTraceback'] = traceback.format_exc()
    raise
finally:
    (out / 'result.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
