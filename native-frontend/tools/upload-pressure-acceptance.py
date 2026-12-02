"""Actual native GUI / owned device-free child upload recovery acceptance."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess

p = argparse.ArgumentParser()
p.add_argument('--exe', type=Path, required=True)
p.add_argument('--out', type=Path, required=True)
p.add_argument('--repeats', type=int, default=10)
a = p.parse_args()
if not 1 <= a.repeats <= 100:
    p.error('repeats must be 1..100')
exe = a.exe.resolve(strict=True)
root = a.out.resolve()
root.mkdir(parents=True, exist_ok=False)

def runtime_hashes():
    return {f.relative_to(exe.parent).as_posix(): hashlib.sha256(f.read_bytes()).hexdigest()
            for f in exe.parent.rglob('*') if f.is_file()}

before = runtime_hashes()
rows = []
for n in range(a.repeats):
    folder = root / str(n)
    folder.mkdir()
    report = folder / 'result.json'
    command = [str(exe), '--upload-pressure-test', str(report)]
    run = subprocess.run(command, capture_output=True, text=True, timeout=30,
                         env={**os.environ, 'SYZYGY_NATIVE_PREVIEW_HOME': str(folder / 'profile')},
                         creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
    (folder / 'process.json').write_text(json.dumps({
        'command': command, 'returncode': run.returncode, 'stdout': run.stdout,
        'stderr': run.stderr}, indent=2), encoding='utf-8')
    data = json.loads(report.read_text(encoding='utf-8')) if report.is_file() else {}
    # Check complete binary patch contents, not just the diagnostic samples.
    # Sources and IPC traces belong to this isolated acceptance run only.
    ipc_file = folder / 'replacement.ipc.json'
    patch_hashes = 0
    payloads_exact = False
    if ipc_file.is_file():
        ipc = json.loads(ipc_file.read_text(encoding='utf-8'))
        final_ids = {m['deck']: m['id'] for m in ipc['messages'] if m.get('t') == 'alloc'}
        payloads_exact = len(final_ids) == 4
        for deck, track_id in final_ids.items():
            source = (folder / f'pressure-{deck}.f32').read_bytes()
            offset = 0
            for patch in ipc['patches']:
                if patch['deck'] != deck or patch['tid'] != track_id:
                    continue
                count = patch['frames']
                expected = b''.join(source[(c * 65536 + offset) * 4:
                                           (c * 65536 + offset + count) * 4] for c in range(2))
                payloads_exact &= (patch['off'] == offset and patch['channels'] == 2
                                   and patch['sha256'] == hashlib.sha256(expected).hexdigest())
                offset += count
                patch_hashes += 1
            payloads_exact &= offset == 65536
    flags = ('saturationDetected', 'pressureCallbacksAndOwnersRetired',
             'finalFourDeckPayloads', 'retryTransportObserved')
    passed = (run.returncode == 0 and data.get('status') == 'PASS'
              and data.get('audioDeviceOpened') is False
              and all(data.get(k) is True for k in flags)
              and data.get('cancelledLoads') == 300 and data.get('supersededLoads') == 96
              and data.get('winnerCallbacks') == [1] * 4
              and data.get('ownersRetired') == 400 and data.get('unexpectedCallbacks') == 0
              and payloads_exact and patch_hashes == 16)
    rows.append({'repeat': n, 'status': 'PASS' if passed else 'FAIL', 'report': str(report),
                 'exactPayloadHashes': patch_hashes, 'payloadsExact': payloads_exact})
    (root / 'result.json').write_text(json.dumps({
        'status': 'RUNNING' if passed else 'FAIL',
        'scope': 'Actual JUCE app / device-free IPC fixture; no native device or shared room',
        'runtimeFiles': before, 'rows': rows}, indent=2), encoding='utf-8')
    if not passed:
        raise SystemExit(f'FAIL repeat {n}: {data}')
    print('PASS', n, flush=True)
unchanged = before == runtime_hashes()
summary = json.loads((root / 'result.json').read_text(encoding='utf-8'))
summary.update(status='PASS' if unchanged else 'FAIL', runtimeUnchanged=unchanged)
(root / 'result.json').write_text(json.dumps(summary, indent=2), encoding='utf-8')
if not unchanged:
    raise SystemExit('Runtime changed during acceptance')
print(f'PASS {len(rows)} repetitions / {len(rows) * 400} upload owners retired')
