"""Alternating first-search benchmark for the library window profile.

Runs the real UsbBrowser with 50k synthetic tracks and four simulated decks.
Reports immediate and prepared first-search blocks, callback gaps, rapid typing
and the refresh/source-switch/panel-close checks. No audio/MIDI device.
"""
import argparse, hashlib, json, os, pathlib, statistics, subprocess, time

OPS = ["first-search-cold", "first-search-warm", "rapid-typing",
       "refresh-source-switch-panel-close"]


def run(exe, folder, label):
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


def summarise(runs):
    summary = {}
    for label in ('baseline', 'candidate'):
        label_runs = [r for r in runs if r['label'] == label]
        if not label_runs:
            continue
        rows = {}
        for op in OPS:
            values = [[r for r in record['result']['results'] if r.get('operation') == op]
                      for record in label_runs]
            values = [v[0] for v in values if v]
            if not values:
                continue
            def med(key):
                data = [v.get(key) for v in values if v.get(key) is not None]
                return statistics.median(data) if data else None
            rows[op] = {
                'runs': len(values),
                'blockMs': med('mainThreadBlockMs'),
                'firstKeyToDisplayMs': med('firstKeyToDisplayMs'),
                'callbackGapP95Ms': statistics.median([v.get('callbackGaps', {}).get('p95Ms', 0) for v in values]),
                'totalMs': med('totalMs'),
                'medianMs': med('medianMs'),
                'pass': all(v.get('pass', True) for v in values),
            }
        summary[label] = rows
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
            runs.append(run(baseline if label == 'baseline' else candidate,
                            out / f'{index:02d}-{label}', label))
            index += 1
    report = {
        'status': 'PASS' if all(r['result']['status'] == 'PASS' for r in runs) else 'FAIL',
        'baselineExeSHA256': hashlib.sha256(baseline.read_bytes()).hexdigest(),
        'candidateExeSHA256': hashlib.sha256(candidate.read_bytes()).hexdigest(),
        'order': order * args.rounds,
        'summary': summarise(runs),
        'scope': ('Real UsbBrowser, 50k synthetic tracks, four simulated decks. '
                  'Synchronous main-thread block and callback-gap measurements; no real library, '
                  'audio/MIDI device, listening, WAN or macOS.'),
    }
    (out / 'ab-result.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps({'status': report['status'],
                      'baselineExeSHA256': report['baselineExeSHA256'],
                      'candidateExeSHA256': report['candidateExeSHA256']}, indent=2))
    for label in ('baseline', 'candidate'):
        print(label)
        for op, row in report['summary'].get(label, {}).items():
            print(f"  {op}: block={row['blockMs']} ms keyToDisplay={row['firstKeyToDisplayMs']} "
                  f"gapP95={row['callbackGapP95Ms']} total={row['totalMs']} median={row['medianMs']} pass={row['pass']}")


if __name__ == '__main__':
    main()
