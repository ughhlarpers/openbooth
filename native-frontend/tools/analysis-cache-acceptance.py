"""Actual native loader cache recovery, isolated profiles and no audio devices."""
import argparse
from array import array
import base64
import copy
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import math
import os
import pathlib
import shutil
import struct
import subprocess
import wave


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def fingerprints(folder):
    return {p.relative_to(folder).as_posix(): digest(p)
            for p in folder.rglob('*') if p.is_file()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--exe', required=True, type=pathlib.Path)
    parser.add_argument('--out', required=True, type=pathlib.Path)
    args = parser.parse_args()
    exe = args.exe.resolve(strict=True)
    root = args.out.resolve()
    root.mkdir(parents=True, exist_ok=False)
    runtime = fingerprints(exe.parent)
    rows = []
    result = {'status': 'FAIL', 'scope': 'Actual JUCE file loading/capture; generated audio; no audio or MIDI devices',
              'runtimeFiles': runtime, 'cases': rows}

    def capture(name, source, profile, candidate=exe, loaded=True):
        folder = root / name
        folder.mkdir()
        command = [str(candidate), '--capture', str(folder / 'capture.png'), str(source)]
        run = subprocess.run(command, env={**os.environ, 'SYZYGY_NATIVE_PREVIEW_HOME': str(profile)},
                             capture_output=True, timeout=210,
                             creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
        (folder / 'stdout.txt').write_bytes(run.stdout)
        (folder / 'stderr.txt').write_bytes(run.stderr)
        report = json.loads((folder / 'capture.json').read_text(encoding='utf-8'))
        (folder / 'process.json').write_text(json.dumps({'command': command, 'exitCode': run.returncode,
            'exeSHA256': digest(candidate)}, indent=2), encoding='utf-8')
        assert report['audioDeviceOpened'] is False, report
        assert report['loaded'] is loaded and (run.returncode == 0) is loaded, report
        return report

    def make_audio(name, silent=False):
        path = root / name
        rate = 8000
        with wave.open(str(path), 'wb') as output:
            output.setparams((2, 2, rate, rate * 20, 'NONE', 'not compressed'))
            for second in range(20):
                samples = bytearray()
                for i in range(rate):
                    t = second + i / rate
                    phase = (t - .125) % .5
                    amplitude = 0 if silent else .6 * math.exp(-phase * 50)
                    value = int(amplitude * math.sin(2 * math.pi * 440 * t) * 32767)
                    samples.extend(struct.pack('<hh', value, value))
                output.writeframes(samples)
        return path

    def cache_path(source, profile):
        return profile / 'SyzygyNativePreview' / 'analysis-v1-r6' / (digest(source) + '.json')

    def make_beat_fixture(name, rate, bpm, intro, duration, break_at=None, changes=(), times=None):
        path = root / (name + '.wav')
        samples = array('h', [0]) * (rate * duration)
        time_seconds = intro
        beat = 0
        changes = iter(changes)
        change = next(changes, None)
        while time_seconds < duration - .25:
            if break_at is None or not break_at[0] <= time_seconds < break_at[1]:
                accent = beat % 4 == 0
                start = round(time_seconds * rate)
                sound = array('h')
                for i in range(round(.077 * rate)):
                    t = i / rate
                    tone = .8 * math.sin(2 * math.pi * (68 if accent else 87) * t) + .2 * math.sin(2 * math.pi * 525 * t)
                    sound.append(round((1 if accent else .52) * 24000 * math.exp(-48 * t) * tone))
                samples[start:start + len(sound)] = sound
                if times is not None:
                    times.append(time_seconds)
            if change and time_seconds >= change[0]:
                bpm = change[1]
                change = next(changes, None)
            beat += 1
            time_seconds += 60 / bpm
        with wave.open(str(path), 'wb') as output:
            output.setparams((1, 2, rate, len(samples), 'NONE', 'not compressed'))
            output.writeframes(samples.tobytes())
        return path

    try:
        source = make_audio('pulse.wav')
        source_hash = digest(source)
        profile = root / 'clean-profile'
        report = capture('clean', source, profile)
        assert report['analysisWorkerInvoked'] is True and report['cacheHit'] is False
        assert abs(report['gridBpm'] - 120) < .01, report
        cached = cache_path(source, profile)
        seed = json.loads(cached.read_text(encoding='utf-8'))
        bands = base64.b64decode(seed['threeBand'], validate=True)
        assert bands and len(bands) % 3 == 0
        rows.append({'case': 'clean-native-analysis', 'status': 'PASS', 'gridBpm': report['gridBpm']})
        original = digest(cached)
        report = capture('reuse', source, profile)
        assert report['cacheHit'] is True and report['analysisWorkerInvoked'] is False
        assert digest(cached) == original
        rows.append({'case': 'valid-cache-reused-byte-identically', 'status': 'PASS'})

        cases = [
            ('cache-directory-is-file', lambda destination: destination.parent),
            ('cache-entry-is-directory', lambda destination: destination / 'existing.txt'),
        ]
        for name, blocker_path in cases:
            profile = root / (name + '-profile')
            cached = cache_path(source, profile)
            blocker = blocker_path(cached)
            blocker.parent.mkdir(parents=True)
            blocker.write_text('leave this intact', encoding='utf-8')
            report = capture(name, source, profile)
            assert report['analysisWorkerInvoked'] is True and report['cacheHit'] is False, report
            assert not report['analysisError'] and abs(report['gridBpm'] - 120) < .01, report
            assert blocker.read_text(encoding='utf-8') == 'leave this intact'
            assert not list(cached.parent.glob('*.tmp'))
            rows.append({'case': name, 'status': 'PASS', 'gridBpm': report['gridBpm']})

        profile = root / 'concurrent-profile'
        with ThreadPoolExecutor(max_workers=2) as captures:
            pending = [captures.submit(capture, f'concurrent-{index}', source, profile)
                       for index in (1, 2)]
            reports = [capture_result.result() for capture_result in pending]
        assert all(not report['analysisError'] and abs(report['gridBpm'] - 120) < .01
                   for report in reports), reports
        cached = cache_path(source, profile)
        assert json.loads(cached.read_text(encoding='utf-8')) == seed
        assert not list(cached.parent.glob('*.tmp'))
        rows.append({'case': 'concurrent-processes-share-cache', 'status': 'PASS'})

        edits = [('bad-base64', 'threeBand', '%%%'), ('empty-wave', 'threeBand', ''),
                 ('incomplete-wave', 'threeBand', base64.b64encode(b'ab').decode()),
                 ('old-revision', 'revision', 5), ('wrong-channels', 'channels', 1),
                 ('missing-confidence', 'confidence', None), ('string-bpm', 'bpm', '120'),
                 ('out-of-range-bpm', 'bpm', 900), ('invalid-confidence', 'confidence', 2),
                 ('missing-key', 'key', None), ('missing-variable-flag', 'variable', None),
                 ('fixed-grid-with-beats', 'beats', [.125, .625])]
        for name, field, value in edits:
            invalid = copy.deepcopy(seed)
            if value is None:
                del invalid[field]
            else:
                invalid[field] = value
            profile = root / (name + '-profile')
            cached = cache_path(source, profile)
            cached.parent.mkdir(parents=True)
            cached.write_text(json.dumps(invalid), encoding='utf-8')
            before = digest(cached)
            report = capture(name, source, profile)
            assert report['cacheHit'] is False and report['analysisWorkerInvoked'] is True, report
            repaired = json.loads(cached.read_text(encoding='utf-8'))
            assert repaired == seed and digest(cached) != before
            rows.append({'case': name, 'status': 'PASS', 'workerRegeneratedCache': True})

        silent = make_audio('silence.wav', silent=True)
        profile = root / 'silent-profile'
        report = capture('silence-clean', silent, profile)
        assert report['analysisWorkerInvoked'] is True and report['gridBpm'] == 0
        cached = cache_path(silent, profile)
        original = digest(cached)
        report = capture('silence-reuse', silent, profile)
        assert report['cacheHit'] is True and report['analysisWorkerInvoked'] is False
        assert report['gridBpm'] == 0 and digest(cached) == original
        rows.append({'case': 'legitimate-silence-reused-without-invented-grid', 'status': 'PASS'})

        # The decode probe swaps only its private copy between hashing and decoding.
        original_inputs = digest(source), digest(silent)
        change_report = root / 'changed-during-decode.json'
        changed = subprocess.run([str(exe), '--decode-file-test', str(source), str(change_report), str(silent)],
                                 capture_output=True, timeout=25,
                                 creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
        report = json.loads(change_report.read_text(encoding='utf-8'))
        assert changed.returncode == 1 and report['status'] == 'FAIL' and report['audioDeviceOpened'] is False
        assert report['message'] == 'Audio file changed while loading. Select it again.', report
        assert not change_report.with_suffix('.f32').exists() and not list(root.glob('decode-test-*'))
        assert original_inputs == (digest(source), digest(silent))
        rows.append({'case': 'decode-rejects-same-size-same-mtime-file-replacement', 'status': 'PASS'})

        same_path = root / 'same-path.wav'
        shutil.copyfile(source, same_path)
        profile = root / 'clean-profile'
        report = capture('same-path-before', same_path, profile)
        assert report['cacheHit'] is True and abs(report['gridBpm'] - 120) < .01
        stamp = same_path.stat()
        swap = same_path.with_suffix('.replacement')
        shutil.copyfile(silent, swap)
        os.utime(swap, ns=(stamp.st_atime_ns, stamp.st_mtime_ns))
        os.replace(swap, same_path)
        assert same_path.stat().st_size == stamp.st_size and same_path.stat().st_mtime_ns == stamp.st_mtime_ns
        report = capture('same-path-after', same_path, profile)
        assert report['cacheHit'] is False and report['analysisWorkerInvoked'] is True and report['gridBpm'] == 0
        assert cache_path(same_path, profile).exists()
        rows.append({'case': 'same-path-replacement-misses-old-analysis-cache', 'status': 'PASS'})

        for name, rate, bpm, intro, duration, break_at in (
            ('low-rate-beats', 8000, 120, 5.125, 32, None),
            ('48k-beats', 48000, 120, .125, 32, None),
            ('steady-with-breakdown', 24000, 120, .125, 100, (20, 30)),
            ('fractional-bpm-with-gap', 44100, 132.5, 5.125, 32, (8, 13)),
        ):
            fixture = make_beat_fixture(name, rate, bpm, intro, duration, break_at=break_at)
            profile = root / (name + '-profile')
            report = capture(name, fixture, profile)
            cached = json.loads(cache_path(fixture, profile).read_text(encoding='utf-8'))
            period = 60 / bpm
            offset = abs(math.remainder(cached['firstBeatSec'] - intro, period)) * 1000
            assert report['analysisWorkerInvoked'] and abs(report['gridBpm'] - bpm) < .15, report
            assert offset < 25, (name, offset)
            rows.append({'case': name, 'status': 'PASS', 'gridBpm': report['gridBpm'], 'beatPhaseErrorMs': offset})

        for name, initial, changes in (
            ('tempo-step', 120, ((45, 128),)),
            ('tempo-step-down', 126, ((56, 118),)),
            ('tempo-step-fractional', 118.5, ((48, 124.75),)),
        ):
            expected = []
            fixture = make_beat_fixture(name, 24000, initial, .125, 100, changes=changes, times=expected)
            profile = root / (name + '-profile')
            report = capture(name, fixture, profile)
            saved = cache_path(fixture, profile)
            analysis = json.loads(saved.read_text(encoding='utf-8'))
            assert report['analysisWorkerInvoked'] and not report['analysisError'] and abs(report['gridBpm']-initial)<.15, report
            beats = analysis['beats']
            assert analysis['variable'] and analysis['threeBand']
            assert report['gridVariable'] and report['gridBeatCount'] == len(beats)
            assert len(beats) == len(expected) and analysis['firstBeatSec'] == beats[0]
            errors = [abs(want - actual)*1000 for want, actual in zip(expected, beats)]
            assert max(errors)<12, (name, max(errors))
            repeated = capture(name+'-reuse', fixture, profile)
            assert repeated['cacheHit'] and not repeated['analysisWorkerInvoked'] and repeated['gridBeatCount']==len(beats)
            rows.append({'case': name, 'status': 'PASS', 'cacheReused': True, 'beats': len(beats), 'maxErrorMs': max(errors)})
            if name=='tempo-step':
                for corrupt, edit in (
                    ('duplicate-variable-beat', lambda data: data['beats'].__setitem__(1,data['beats'][0])),
                    ('wrong-variable-origin', lambda data: data.__setitem__('firstBeatSec',.5)),
                    ('wrong-initial-variable-bpm', lambda data: data.__setitem__('bpm',128)),
                ):
                    bad = copy.deepcopy(analysis)
                    edit(bad)
                    recovery_profile = root / (corrupt+'-profile')
                    entry = cache_path(fixture, recovery_profile)
                    entry.parent.mkdir(parents=True)
                    entry.write_text(json.dumps(bad), encoding='utf-8')
                    repaired = capture(corrupt, fixture, recovery_profile)
                    assert repaired['analysisWorkerInvoked'] and not repaired['cacheHit'] and repaired['gridVariable']
                    assert json.loads(entry.read_text(encoding='utf-8'))==analysis
                    rows.append({'case': corrupt, 'status': 'PASS', 'workerRegeneratedCache': True})

        for name, changes, gap in (
            ('unobserved-tempo-step', ((45, 128),), (40, 60)),
            ('three-tempos', ((41, 136), (59, 128)), None),
        ):
            fixture = make_beat_fixture(name, 24000, 120, .125, 100, break_at=gap, changes=changes)
            profile = root / (name + '-profile')
            report = capture(name, fixture, profile)
            cached = json.loads(cache_path(fixture, profile).read_text(encoding='utf-8'))
            assert report['analysisWorkerInvoked'] and not report['analysisError'] and report['gridBpm']==0, report
            assert not cached['variable'] and not cached['beats'] and cached['threeBand']
            rows.append({'case': name+'-keeps-waveform-without-unproven-grid', 'status': 'PASS'})

        # Mutate an OWNED COPY only, to prove bad worker output cannot be published.
        copied_runtime = root / 'bad-worker-runtime'
        shutil.copytree(exe.parent, copied_runtime)
        bad_output = copy.deepcopy(seed)
        bad_output['identity'] = '0' * 64
        (copied_runtime / 'analyze.cjs').write_text(
            "require('node:fs').writeFileSync(process.argv[7],JSON.stringify("
            + json.dumps(bad_output) + "));\n", encoding='utf-8')
        profile = root / 'bad-worker-profile'
        cached = cache_path(source, profile)
        cached.parent.mkdir(parents=True)
        cached.write_text('{"broken":true}', encoding='utf-8')
        prior = digest(cached)
        report = capture('bad-worker', source, profile, copied_runtime / exe.name, loaded=True)
        assert 'does not match decoded audio' in report['analysisError'], report
        assert report['analysisWorkerInvoked'] is True, report
        assert digest(cached) == prior, 'Invalid worker replaced cache'
        rows.append({'case': 'invalid-worker-output-not-published', 'status': 'PASS'})
        assert digest(source) == source_hash and fingerprints(exe.parent) == runtime
        result['status'] = 'PASS'
        result['sourceUnchanged'] = True
        print('PASS', len(rows), 'native cache checks', flush=True)
    except Exception as error:
        result['error'] = repr(error)
        raise
    finally:
        (root / 'result.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')


if __name__ == '__main__':
    main()
