"""Alternating device-free library-window benchmark.

Runs the real UsbBrowser component with a generated 50k-track catalogue and
four simulated decks. Measures initial display, search, playlist changes,
selection preservation and drag-to-four-decks. Also runs the existing
--library-drag-test functional check. No audio/MIDI device or real library.
"""
import argparse, hashlib, json, os, pathlib, statistics, subprocess, time

OPERATIONS = ["initial-catalog", "first-search", "search:Track 000123", "search:Artist 42",
              "search:track 0001", "search:no-such-track", "playlist:1",
              "playlist:33", "playlist:100", "refresh-preserve-selection"]


def run_profile(exe, folder, label):
    folder.mkdir(parents=True, exist_ok=False)
    env = {**os.environ, 'SYZYGY_NATIVE_PREVIEW_HOME': str(folder / 'profile')}
    began = time.time()
    proc = subprocess.run([str(exe), '--library-window-profile', str(folder / 'native.json')],
                          env=env, timeout=180, capture_output=True, text=True)
    path = folder / 'native.json'
    if not path.is_file():
        raise SystemExit(f'{label} produced no result: {proc.stderr[-500:]}')
    result = json.loads(path.read_text(encoding='utf-8'))
    if result.get('status') != 'PASS':
        raise SystemExit(f'{label} profile failed: {result.get("message")}')
    (folder / 'stdout.txt').write_text(proc.stdout, encoding='utf-8')
    (folder / 'stderr.txt').write_text(proc.stderr, encoding='utf-8')
    return {'label': label, 'folder': folder, 'wallSeconds': time.time() - began, 'result': result}


def run_drag(exe, folder, label):
    folder.mkdir(parents=True, exist_ok=False)
    env = {**os.environ, 'SYZYGY_NATIVE_PREVIEW_HOME': str(folder / 'profile')}
    proc = subprocess.run([str(exe), '--library-drag-test', str(folder / 'result.json')],
                          env=env, timeout=120, capture_output=True, text=True)
    data = json.loads((folder / 'result.json').read_text(encoding='utf-8'))
    return {'label': label, 'exit': proc.returncode, **data}


def summarise(runs):
    summary = {}
    for label in ('baseline', 'candidate'):
        label_runs = [r for r in runs if r['label'] == label]
        if not label_runs:
            continue
        by_operation = {}
        for operation in OPERATIONS:
            values = []
            for record in label_runs:
                for row in record['result']['results']:
                    if row.get('operation') == operation:
                        values.append(row)
            if not values:
                continue
            def med(key):
                data = [v.get(key) for v in values if v.get(key) is not None]
                return statistics.median(data) if data else None
            by_operation[operation] = {
                'runs': len(values),
                'blockMs': med('mainThreadBlockMs'),
                'visibleRows': med('visibleRows'),
                'countOk': all(v.get('countOk', True) for v in values),
                'playlistOrder': all(v.get('playlistOrder', True) for v in values),
                'selectionPreserved': all(v.get('selectionPreserved', True) for v in values),
            }
        drag = [r['result']['results'][-1] for r in label_runs]
        summary[label] = {
            'operations': by_operation,
            'dragPayloadValid': all(r.get('payloadValid') for r in drag),
            'dragStableIdentity': all(r.get('stableIdentity') for r in drag),
            'dragDrops': [r.get('drops') for r in drag],
        }
    return summary


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--baseline-exe', type=pathlib.Path, required=True)
    ap.add_argument('--candidate-exe', type=pathlib.Path, required=True)
    ap.add_argument('--out', type=pathlib.Path, required=True)
    ap.add_argument('--rounds', type=int, default=3)
    args = ap.parse_args()
    baseline = args.baseline_exe.resolve(strict=True)
    candidate = args.candidate_exe.resolve(strict=True)
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    order = ['baseline', 'candidate', 'candidate', 'baseline']
    runs, index = [], 0
    for _ in range(args.rounds):
        for label in order:
            runs.append(run_profile(baseline if label == 'baseline' else candidate,
                                    out / f'{index:02d}-{label}', label))
            index += 1
    drags = [run_drag(baseline, out / 'drag-baseline', 'baseline'),
             run_drag(candidate, out / 'drag-candidate', 'candidate')]
    report = {
        'status': 'PASS' if all(d['status'] == 'PASS' for d in drags) else 'FAIL',
        'baselineExeSHA256': hashlib.sha256(baseline.read_bytes()).hexdigest(),
        'candidateExeSHA256': hashlib.sha256(candidate.read_bytes()).hexdigest(),
        'order': order * args.rounds,
        'runs': [{'label': r['label'], 'folder': str(r['folder']), 'wallSeconds': r['wallSeconds']} for r in runs],
        'summary': summarise(runs),
        'dragTests': drags,
        'scope': ('Real UsbBrowser component, 50,000 synthetic tracks, 128 playlists, 32,768 entries, '
                  'four simulated decks via live-stub.cjs. Synchronous main-thread block times; '
                  'no real collection/USB file, audio/MIDI device, listening or network.'),
    }
    (out / 'ab-result.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps({'status': report['status'],
                      'baselineExeSHA256': report['baselineExeSHA256'],
                      'candidateExeSHA256': report['candidateExeSHA256']}, indent=2))
    for label in ('baseline', 'candidate'):
        print(label)
        for operation, row in report['summary'].get(label, {}).get('operations', {}).items():
            print(f"  {operation}: block={row['blockMs']:.2f} ms visible={row['visibleRows']} "
                  f"countOk={row['countOk']} order={row['playlistOrder']} selection={row['selectionPreserved']}")


if __name__ == '__main__':
    main()
