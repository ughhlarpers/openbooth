"""Compare owned pending landing logic with actual guarded native numeric execution."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import traceback

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--exe', required=True, type=Path)
p.add_argument('--engine', required=True, type=Path)
p.add_argument('--out', required=True, type=Path)
a = p.parse_args()
exe, engine = a.exe.resolve(strict=True), a.engine.resolve(strict=True)
out = a.out.resolve()
out.mkdir(parents=True, exist_ok=False)
sha = lambda path: hashlib.sha256(path.read_bytes()).hexdigest()
result = dict(status='FAIL', scope='One pending transport numeric landing only. No direct-message parser, full queue, session clock/order, PCM, device or live backend claim.',
              exeSha256=sha(exe), engineSha256=sha(engine))
try:
    probe = Path(__file__).with_name('native-deck-render-probe.py')
    process = subprocess.run([sys.executable, str(probe), '--engine', str(engine), '--pending-transport', '--out', str(out / 'native')], capture_output=True, text=True, timeout=30)
    (out / 'native.log').write_text(process.stdout + '\n' + process.stderr, encoding='utf-8')
    assert process.returncode == 0, process.stderr
    native = json.loads((out / 'native/result.json').read_text(encoding='utf-8'))
    assert native['status'] == 'PASS' and native['cases'] == 196 and native['guardsIntact'] and not native['audioSourceRead'] and not native['audioDeviceOpened']
    queries, expected = [], []
    for row in native['rows']:
        for context, observed in [(row['now'], row['observed'])] + ([(row['due'], row['atDue'])] if 'atDue' in row else []):
            before = row['before']
            queries.append(' '.join(map(str, [context, row['due'], row['position'], row['commandRate'], int(row['playing']), int(row['immediate']),
                                              before['anchorTime'], before['anchorPosition'], before['rate'], int(before['playing'])])))
            expected.append([1 if observed['pending'] else 2, observed['anchorTime'], observed['anchorPosition'], observed['rate'], int(observed['playing'])])
    assert len(queries) == 224
    source = out / 'queries.txt'
    source.write_text('\n'.join(queries) + '\n', encoding='utf-8')
    destination = out / 'owned.txt'
    process = subprocess.run([str(exe), '--pending-landings', str(source), str(destination)], capture_output=True, text=True, timeout=10)
    (out / 'owned.log').write_text(process.stdout + '\n' + process.stderr, encoding='utf-8')
    assert process.returncode == 0, process.stderr
    observed = [[float(value) for value in line.split()] for line in destination.read_text().splitlines()]
    assert len(observed) == len(expected)
    for index, (actual, reference) in enumerate(zip(observed, expected)):
        assert actual == reference, (index, queries[index], actual, reference)
    assert sha(exe) == result['exeSha256'] and sha(engine) == result['engineSha256']
    result.update(status='PASS', nativeCases=196, exactStateComparisons=224, futureCasesConsumedAtDue=28,
                  numericProbeSha256=sha(probe), entryPointCalled=False, fullQueueVerified=False, liveIntegrated=False)
except Exception as error:
    result.update(error=repr(error), traceback=traceback.format_exc())
finally:
    (out / 'result.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
if result['status'] != 'PASS':
    raise SystemExit(result.get('traceback', 'FAIL'))
print('PASS 224 exact native pending-transport states', flush=True)
