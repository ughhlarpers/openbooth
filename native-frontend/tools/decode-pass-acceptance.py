"""Real native decoder contracts and optional alternating two-pass comparison; no devices."""
import argparse
import array
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import statistics
import struct
import subprocess
import sys
import time
import traceback
import wave


def sha(path):
    h = hashlib.sha256()
    with path.open('rb') as f:
        for block in iter(lambda: f.read(1024 * 1024), b''):
            h.update(block)
    return h.hexdigest()


def runtime(folder):
    return {p.relative_to(folder).as_posix(): sha(p) for p in folder.rglob('*') if p.is_file()}


def generate_fixtures(folder):
    """Create only new owned files; installed FFmpeg is a test dependency, never bundled."""
    folder.mkdir(parents=True, exist_ok=False)
    for name, frames, channels, rate in [('mono-edge', 65535, 1, 48000),
                                        ('stereo-edge', 65537, 2, 44100),
                                        ('four-channel', 65539, 4, 48000),
                                        ('stereo-long', 44100 * 120 + 123, 2, 44100)]:
        with wave.open(str(folder / (name + '.wav')), 'wb') as w:
            w.setnchannels(channels)
            w.setsampwidth(2)
            w.setframerate(rate)
            for start in range(0, frames, 65536):
                data = bytearray()
                for i in range(start, min(frames, start + 65536)):
                    for c in range(channels):
                        data += struct.pack('<h', ((i * (37 + c * 34)) % (50001 - c * 2000)) - (25000 - c * 1000))
                w.writeframesraw(data)
    ffmpeg = shutil.which('ffmpeg')
    if not ffmpeg:
        raise RuntimeError('Fixture generation requires an installed FFmpeg')
    for extension, options in [('flac', ['-c:a', 'flac']),
                               ('mp3', ['-c:a', 'libmp3lame', '-b:a', '192k']),
                               ('ogg', ['-c:a', 'libvorbis', '-q:a', '5'])]:
        subprocess.run([ffmpeg, '-hide_banner', '-loglevel', 'error', '-i', str(folder / 'stereo-long.wav'),
                        *options, str(folder / ('stereo-long.' + extension))], check=True, timeout=60,
                       creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
    for name, invalid in [('float-valid', False), ('float-invalid', True)]:
        samples = bytearray()
        for i in range(65537):
            samples += struct.pack('<ff', float('nan') if invalid and i == 65536 else (i % 17 - 8) * .25,
                                   (i % 29 - 14) * .125)
        fmt = struct.pack('<HHIIHH', 3, 2, 48000, 48000 * 8, 8, 32)
        data = b'fmt ' + struct.pack('<I', len(fmt)) + fmt + b'data' + struct.pack('<I', len(samples)) + samples
        (folder / (name + '.wav')).write_bytes(b'RIFF' + struct.pack('<I', len(data) + 4) + b'WAVE' + data)
    (folder / 'unsupported.txt').write_text('Not an audio file', encoding='utf-8')


def lossless_reference(path):
    """Independent PCM16 WAV -> planar Float32 reference, bounded blocks."""
    h = hashlib.sha256()
    with wave.open(str(path), 'rb') as w:
        assert w.getsampwidth() == 2
        channels = w.getnchannels()
        for c in range(min(2, channels)):
            w.rewind()
            while data := w.readframes(65536):
                samples = array.array('h', data)
                if sys.byteorder != 'little':
                    samples.byteswap()
                floats = array.array('f', (value / 32768 for value in samples[c::channels]))
                if sys.byteorder != 'little':
                    floats.byteswap()
                h.update(floats.tobytes())
    return h.hexdigest()


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--exe', type=Path, required=True)
    p.add_argument('--baseline-exe', type=Path)
    p.add_argument('--fixtures', type=Path, help='Reuse existing owned fixtures; otherwise generate below output')
    p.add_argument('--out', type=Path, required=True)
    a = p.parse_args()
    exe = a.exe.resolve(strict=True)
    baseline = a.baseline_exe.resolve(strict=True) if a.baseline_exe else None
    out = a.out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    if a.fixtures:
        fixtures = a.fixtures.resolve(strict=True)
    else:
        fixtures = out / 'fixtures'
        generate_fixtures(fixtures)
    original = runtime(exe.parent)
    baseline_files = runtime(baseline.parent) if baseline else None
    source_hashes = {p.name: sha(p) for p in fixtures.iterdir() if p.is_file()}
    rows = []
    result = {'status': 'FAIL', 'scope': 'Actual JUCE decoder only; no analysis, engine or audio/MIDI devices',
              'runtimeFiles': original, 'baselineRuntimeFiles': baseline_files, 'cases': rows,
              'timingScope': 'Alternating warm-cache decode+planar-write+flush; excludes file identity, reader construction and process startup'}

    def run(candidate, source, name, failure=False):
        report_path = out / (name + '.json')
        started = time.monotonic()
        proc = subprocess.run([str(candidate), '--decode-file-test', str(source), str(report_path)],
                              env={**os.environ, 'SYZYGY_NATIVE_PREVIEW_HOME': str(out / ('profile-' + name))},
                              capture_output=True, timeout=90,
                              creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
        report = json.loads(report_path.read_text(encoding='utf-8'))
        assert not report['audioDeviceOpened'] and not report['midiDeviceOpened']
        assert (proc.returncode != 0) == failure, (name, proc.returncode, proc.stderr)
        assert report['status'] == ('FAIL' if failure else 'PASS'), report
        report['processWallMs'] = (time.monotonic() - started) * 1000
        if failure:
            assert not report_path.with_suffix('.f32').exists(), 'Failed decode published PCM'
        else:
            pcm = report_path.with_suffix('.f32')
            assert pcm.stat().st_size == report['frames'] * report['channels'] * 4
            assert sha(pcm) == report['pcmSHA256']
            assert report['sourceIdentity'] == source_hashes[source.name]
            assert math.isfinite(report['decodeMs']) and report['decodeMs'] >= 0
        return report

    try:
        names = ['mono-edge.wav', 'stereo-edge.wav', 'four-channel.wav', 'stereo-long.wav',
                 'stereo-long.flac', 'stereo-long.mp3', 'stereo-long.ogg', 'float-valid.wav']
        references = {name: lossless_reference(fixtures / name) for name in names if name.endswith('.wav') and name != 'float-valid.wav'}
        references['stereo-long.flac'] = references['stereo-long.wav']
        # This fixture deliberately includes finite values above unity, independently arranged by channel.
        data = (fixtures / 'float-valid.wav').read_bytes()[44:]
        h = hashlib.sha256()
        for c in range(2):
            for i in range(c * 4, len(data), 8):
                h.update(data[i:i + 4])
        references['float-valid.wav'] = h.hexdigest()
        for name in names:
            r = run(exe, fixtures / name, 'candidate-' + name)
            assert r['readerCalls'] == math.ceil(r['frames'] / 65536), r
            if name in references:
                assert r['pcmSHA256'] == references[name], ('Independent PCM mismatch', name)
            if baseline:
                b = run(baseline, fixtures / name, 'baseline-' + name)
                assert r['pcmSHA256'] == b['pcmSHA256'], ('Baseline PCM mismatch', name)
                assert [r[k] for k in ('frames', 'rate', 'channels')] == [b[k] for k in ('frames', 'rate', 'channels')]
                assert b['readerCalls'] == r['readerCalls'] * r['channels']
            rows.append({'case': name, 'status': 'PASS', 'report': r})
            print('PASS', name, flush=True)
        for name in ['float-invalid.wav', 'unsupported.txt']:
            r = run(exe, fixtures / name, 'invalid-' + name, True)
            rows.append({'case': name, 'status': 'PASS', 'report': r})
            print('PASS rejected', name, flush=True)
        if baseline:
            measurements = {}
            for ext in ['wav', 'flac', 'mp3', 'ogg']:
                values = {'baseline': [], 'candidate': []}
                for iteration in range(3):
                    order = [('baseline', baseline), ('candidate', exe)]
                    if iteration % 2:
                        order.reverse()
                    for kind, candidate in order:
                        name = f'timed-{ext}-{iteration}-{kind}'
                        r = run(candidate, fixtures / ('stereo-long.' + ext), name)
                        assert r['pcmSHA256'] == next(row['report']['pcmSHA256'] for row in rows if row['case'] == 'stereo-long.' + ext)
                        values[kind].append(r['decodeMs'])
                        (out / (name + '.f32')).unlink()  # Owned repeat; exact hash remains in its JSON.
                values['medianBaselineMs'] = statistics.median(values['baseline'])
                values['medianCandidateMs'] = statistics.median(values['candidate'])
                values['medianChangePercent'] = 100 * (values['medianCandidateMs'] / values['medianBaselineMs'] - 1)
                measurements[ext] = values
            result['measurements'] = measurements
        assert runtime(exe.parent) == original
        if baseline:
            assert runtime(baseline.parent) == baseline_files
        assert {p.name: sha(p) for p in fixtures.iterdir() if p.is_file()} == source_hashes
        assert not list(out.glob('decode-test-*')), 'Private decoder temporary directory retained'
        result['status'] = 'PASS'
    except Exception:
        result['errorTraceback'] = traceback.format_exc()
        raise
    finally:
        (out / 'result.json').write_text(json.dumps(result, indent=2), encoding='utf-8')


if __name__ == '__main__':
    main()
