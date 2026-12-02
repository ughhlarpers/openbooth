"""Validate the finite experimental DSP executable, never the live application."""
import argparse
import hashlib
import json
import pathlib
import subprocess
import time
import numpy as np

p = argparse.ArgumentParser()
p.add_argument('--exe', required=True, type=pathlib.Path)
p.add_argument('--out', required=True, type=pathlib.Path)
a = p.parse_args()
out = a.out.resolve()
out.mkdir(parents=True, exist_ok=False)
result = dict(status='FAIL', scope='Finite standalone mathematical render; not integrated into the engine, programme/CUE, or shared playback. No output device, listening, WAN, or live CPU claim.')
try:
    started = time.perf_counter()
    run = subprocess.run([str(a.exe.resolve()), str(out/'fixtures')], capture_output=True, text=True, timeout=60)
    (out/'stdout.txt').write_text(run.stdout)
    (out/'stderr.txt').write_text(run.stderr)
    assert run.returncode == 0, run.stderr
    contracts = json.loads(run.stdout)
    assert contracts['status'] == 'PASS' and contracts['contracts'] == 35
    assert contracts['renderedCases'] == 25 and contracts['deviceOpened'] is False
    rows = []
    files = sorted((out/'fixtures').glob('*.f32'))
    assert len(files) == 25
    candidate_errors, reference_errors = [], []
    for file in files:
        samples = np.fromfile(file, dtype='<f4').reshape(-1, 2)
        rate = 48000 if file.name.startswith('quiet') else int(file.name.split('-')[1])
        assert samples.shape == (rate*3, 2) and np.isfinite(samples).all()
        peaks = []
        rms = np.sqrt(np.mean(samples[rate:].astype(np.float64)**2, axis=0))
        assert np.all(rms > .001)
        for channel in range(2):
            x = samples[rate:,channel].astype(np.float64)
            spectrum = np.abs(np.fft.rfft((x-x.mean())*np.hanning(len(x)), 1<<20))
            frequencies = np.fft.rfftfreq(1<<20, 1/rate)
            band = (frequencies > 350) & (frequencies < 800)
            peaks.append(float(frequencies[band][np.argmax(spectrum[band])]))
        errors = [abs(got-expected) for got,expected in zip(peaks,[440,660])]
        candidate = 'stereo' in file.name
        if candidate:
            assert max(errors) < 4, (file.name,peaks)
            candidate_errors.extend(errors)
        else:
            reference_errors.extend(errors)
        rows.append(dict(file=file.name,frames=len(samples),rate=rate,channels=2,
                         frequencyHz=peaks,rms=rms.tolist(),candidate=candidate,
                         sha256=hashlib.sha256(file.read_bytes()).hexdigest()))
    # Sensitivity gate: this fixture must expose the known left-only mechanism.
    assert max(reference_errors) > 10
    result.update(status='PASS',contracts=contracts,rows=rows,
                  maximumCandidatePitchErrorHz=max(candidate_errors),
                  maximumLeftOnlyPitchErrorHz=max(reference_errors),
                  pitchToleranceHz=4,elapsedSeconds=time.perf_counter()-started,
                  executableSha256=hashlib.sha256(a.exe.read_bytes()).hexdigest())
except Exception as error:
    result['error'] = str(error)
    raise
finally:
    (out/'result.json').write_text(json.dumps(result,indent=2))
print(json.dumps({k:v for k,v in result.items() if k != 'rows'},indent=2))
