"""Actual numeric native pending placement audio vs the owned resolved consumer."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import traceback
import numpy as np

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--exe', type=Path, required=True)
p.add_argument('--engine', type=Path, required=True)
p.add_argument('--out', type=Path, required=True)
p.add_argument('--paused', action='store_true', help='Stop/resume and start-from-paused native cases')
p.add_argument('--cdj-pause', action='store_true', help='Compare paused CDJ frame repeats, stop and restart')
a = p.parse_args()
if a.cdj_pause:
    a.paused = True
exe, engine = a.exe.resolve(strict=True), a.engine.resolve(strict=True)
out = a.out.resolve()
out.mkdir(parents=True, exist_ok=False)
sha = lambda path: hashlib.sha256(path.read_bytes()).hexdigest()
rows = []
result = dict(status='FAIL', rows=rows, exeSha256=sha(exe), engineSha256=sha(engine),
              paused=a.paused, cdjPause=a.cdj_pause,
              scope='Finite actual mapped native pending transport PCM/anchor/path versus owned consumer. No direct-message parser, full queue, studio, device or live backend admission.')


def run(name, command):
    process = subprocess.run(list(map(str, command)), capture_output=True, text=True, timeout=30)
    (out / (name + '.log')).write_text(process.stdout + '\n' + process.stderr, encoding='utf-8')
    assert process.returncode == 0, (name, process.returncode, process.stderr)


try:
    cases = []
    for looping in [False, True]:
        for initial, target, late, immediate in [(1, 1, 0, False), (1, 1.2, 0, False), (1.2, 1.004, 0, False), (1.2, 1.002, 0, False),
                                                  (1, 1.2, .1, False), (1, 1.2, .1, True), (1, 1.2, .15, True), (1, 1.2, -.05, False),
                                                  (1.2, 1.002, -.05, False), (1.2, 1.2, .15, True), (1.2, 1.004, .1, False)]:
            cases.append(dict(track=24000, output=48000, initial=initial, target=target, late=late, immediate=immediate, looping=looping))
    cases += [dict(track=track, output=output, initial=1.2, target=1, late=.1, immediate=False, looping=False)
              for track, output in [(44100, 48000), (48000, 44100), (96000, 96000)]]
    if a.paused:
        cases = [dict(track=24000, output=48000, initial=initial, target=target, late=late, immediate=immediate, looping=looping, pauseMode=mode)
                 for looping in [False, True] for mode in ['stop-resume', 'start']
                 for initial, target, late, immediate in [(1, 1, 0, False), (1.2, 1.004, 0, False), (1.2, 1.002, .1, False), (1, 1.2, .1, True), (1.2, 1.004, -.05, False)]]
        cases += [dict(track=track, output=output, initial=1.2, target=1.004, late=.1, immediate=False, looping=False, pauseMode='stop-resume')
                  for track, output in [(44100, 48000), (48000, 44100), (96000, 96000)]]
    if a.cdj_pause:
        # The frame before track start may be partly or entirely unavailable.
        for position in (0.0, .04):
            cases.append(dict(track=44100, output=48000, initial=1, target=1.2, late=0,
                              immediate=False, looping=False, pauseMode='stop-resume', position=position))
        for looping in (False, True):
            cases.append(dict(track=24000, output=48000, initial=1, target=1, late=0,
                              immediate=False, looping=looping, pauseMode='reposition'))
    for index, case in enumerate(cases):
        folder = out / str(index)
        folder.mkdir()
        track, rate = case['track'], case['output']
        t = np.arange(track * 6, dtype=np.float64) / track
        samples = np.column_stack((.4 * np.sin(2 * np.pi * 223 * t) * np.exp(-9 * (t % .37)),
                                   .3 * np.cos(2 * np.pi * 337 * t) * np.exp(-11 * ((t + .04) % .41))))
        source = folder / 'source.f32'
        samples.astype('<f4').tofile(source)
        command = [sys.executable, str(Path(__file__).with_name('native-deck-render-probe.py')), '--engine', engine, '--source', source,
                   '--out', folder / 'native', '--track-rate', track, '--output-rate', rate, '--steady', '--rate', case['initial'],
                   '--placement-frame', 24576, '--placement-rate', case['target'], '--placement-lateness', case['late']]
        if case['immediate']:
            command += ['--placement-immediate']
        if case['looping']:
            command += ['--loop-start', 1, '--loop-end', 1.233]
        mode = case.get('pauseMode')
        if mode in ('stop-resume', 'reposition'):
            command += ['--placement-stop', '--resume-frame', 49152]
        if mode in ('start', 'reposition'):
            command += ['--initial-paused']
        target_position = case.get('position', 2)
        if a.cdj_pause:
            command += ['--cdj-pause', '--placement-position', target_position]
        run(f'{index}-native', command)
        options = {'stop-resume': '--pause-placement', 'start': '--start-placement', 'reposition': '--paused-reposition'}
        option = options.get(mode, '--placement')
        run(f'{index}-owned', [exe, option, folder / 'owned', source, track, rate, case['initial'], case['target'], case['late'], int(case['immediate']), int(case['looping']), *(['--cdj', target_position] if a.cdj_pause else [])])
        native = np.fromfile(folder / 'native/native.f32', dtype='<f4').reshape(-1, 2)
        report = json.loads((folder / 'native/result.json').read_text(encoding='utf-8'))
        expected = np.array([[s['frame'], s['anchorTime'], s['anchorPosition'], s['rate'], s['path'], int(s['pending']), int(s['playing'])] for s in report['positions']])
        row = dict(case=case, status='FAIL', frames=rate * 3)
        rows.append(row)
        paused = np.zeros(rate * 3, dtype=bool)
        start = 0
        for state in report['positions']:
            if not state['playing']:
                paused[start:state['frame']] = True
            start = state['frame']
        if a.paused:
            assert paused.any()
            if a.cdj_pause:
                repeat_frames = int(np.floor(.1736 * rate + .5))
                window = native[paused]
                # This fixture has one uninterrupted pause, including delayed landings.
                assert np.count_nonzero(np.diff(np.flatnonzero(paused)) != 1) == 0
                assert len(window) > repeat_frames
                if mode == 'reposition':
                    # The original sampler finishes the window that was already
                    # audible when the new anchor arrived, then starts the new one.
                    next_repeat = ((24576 + repeat_frames - 1) // repeat_frames) * repeat_frames
                    assert np.array_equal(window[24576:next_repeat], window[24576-repeat_frames:next_repeat-repeat_frames])
                    assert not np.array_equal(window[next_repeat:next_repeat+repeat_frames], window[:repeat_frames])
                    assert np.array_equal(window[next_repeat:-repeat_frames], window[next_repeat+repeat_frames:])
                else:
                    assert np.array_equal(window[:-repeat_frames], window[repeat_frames:]), 'Native repeat period changed'
                if target_position == 0:
                    assert not np.any(window), 'Read before beginning of track'
                else:
                    assert np.max(np.abs(window)) > .01 and np.ptp(window) > .05, 'Missing paused audition'
                row['repeatFrames'] = repeat_frames
            else:
                assert not np.any(native[paused]), 'Native vinyl pause is not raw sample silence'
            row['pausedFrames'] = int(paused.sum())
        for mode in ['reference', 'corrected']:
            actual = np.fromfile(folder / f'owned/{mode}.f32', dtype='<f4').reshape(-1, 2)
            assert actual.shape == native.shape and np.isfinite(actual).all()
            if a.paused and not a.cdj_pause:
                assert not np.any(actual[paused]), 'Owned source leaked samples during native paused interval'
            error = float(np.max(np.abs(actual.astype(np.float64) - native.astype(np.float64))))
            row[mode + 'MaxError'] = error
            row[mode + 'BitExact'] = actual.tobytes() == native.tobytes()
            assert error <= 1e-6, (index, mode, error)
            motion = np.loadtxt(folder / f'owned/{mode}.csv', delimiter=',', ndmin=2)
            assert np.array_equal(motion, expected), (index, 'anchor/rate/path/pending divergence')
        row.update(status='PASS', bitExact=row['referenceBitExact'] and row['correctedBitExact'], nativeSha256=sha(folder / 'native/native.f32'))
        print('PASS placement', index, case, row['correctedMaxError'], flush=True)
    result.update(status='PASS', cases=len(rows), pcmComparisons=2*len(rows), byteExactComparisons=sum(row[mode+'BitExact'] for row in rows for mode in ['reference','corrected']), fullQueueVerified=False, liveIntegrated=False)
except Exception as error:
    result.update(error=repr(error), traceback=traceback.format_exc())
finally:
    (out / 'result.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
if result['status'] != 'PASS':
    raise SystemExit(result.get('traceback', 'FAIL'))
