"""DC-biased independent stereo tones through the existing editable C++ bend renderer."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import time
import traceback
import numpy as np

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--exe', required=True, type=Path)
p.add_argument('--out', required=True, type=Path)
p.add_argument('--single', action='store_true', help='Only the original 48k/1.2x failing counterexample')
a = p.parse_args()
exe = a.exe.resolve(strict=True)
out = a.out.resolve()
out.mkdir(parents=True, exist_ok=False)
rows, issues = [], []
digest = hashlib.sha256(exe.read_bytes()).hexdigest()
result = {'status': 'FAIL', 'scope': 'Existing editable C++ per-deck renderer, finite file only. Not live engine/app/DAC/CUE/WAN/callback admission',
          'executableSha256': digest, 'rows': rows, 'issues': issues, 'pitchToleranceHz': 4, 'dcTolerance': .0005}
try:
    if not a.single:
        contracts = subprocess.run([str(exe), '--dc-contracts'], capture_output=True, text=True, timeout=10)
        (out / 'contracts.stdout.txt').write_text(contracts.stdout, encoding='utf-8')
        (out / 'contracts.stderr.txt').write_text(contracts.stderr, encoding='utf-8')
        assert contracts.returncode == 0, contracts.stderr
        checked = json.loads(contracts.stdout)
        assert checked['status'] == 'PASS' and checked['contracts'] == 5 and not checked['deviceOpened']
        result['contracts'] = checked
    cases = [(48000, 1.2, .4, -.25)] if a.single else [
        (rate, speed, left, right) for rate in (44100, 48000) for speed in (.8, .97, 1.03, 1.2)
        for left, right in ((0, 0), (.4, -.25), (-.4, .25))]
    started = time.perf_counter()
    for index, (rate, speed, left, right) in enumerate(cases):
        folder = out / str(index)
        run = subprocess.run([str(exe), '--dc-tone', str(folder), str(rate), str(speed), str(left), str(right)],
                             capture_output=True, text=True, timeout=30)
        assert run.returncode == 0, run.stderr
        assert json.loads(run.stdout)['deviceOpened'] is False
        pcm = folder / 'dc-stereo.f32'
        samples = np.fromfile(pcm, dtype='<f4').reshape(-1, 2).astype(np.float64)
        assert samples.shape == (rate * 3, 2) and np.isfinite(samples).all()
        tail = samples[rate:]
        means = tail.mean(axis=0)
        frequencies = np.fft.rfftfreq(1 << 20, 1 / rate)
        band = (frequencies > 350) & (frequencies < 800)
        peaks = []
        for channel in range(2):
            signal = tail[:, channel] - means[channel]
            spectrum = np.abs(np.fft.rfft(signal * np.hanning(len(signal)), 1 << 20))
            peaks.append(float(frequencies[band][np.argmax(spectrum[band])]))
        errors = [abs(got - target) for got, target in zip(peaks, (440, 660))]
        dc_errors = [abs(got - target) for got, target in zip(means, (left, right))]
        passed = max(errors) < 4 and max(dc_errors) < .0005
        row = {'rate': rate, 'speed': speed, 'inputDC': [left, right], 'frequencyHz': peaks,
               'frequencyErrorHz': errors, 'meanOutput': means.tolist(), 'meanError': dc_errors,
               'status': 'PASS' if passed else 'FAIL', 'pcmSHA256': hashlib.sha256(pcm.read_bytes()).hexdigest()}
        rows.append(row)
        if not passed:
            issues.append(row)
        print(row['status'], rate, speed, left, right, peaks, flush=True)
    assert hashlib.sha256(exe.read_bytes()).hexdigest() == digest
    result['elapsedSeconds'] = time.perf_counter() - started
    result['status'] = 'FAIL' if issues else 'PASS'
except Exception:
    result['errorTraceback'] = traceback.format_exc()
    raise
finally:
    (out / 'result.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
if issues:
    raise SystemExit('FAIL DC/pitch acceptance; actual evidence retained')
