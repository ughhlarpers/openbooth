"""Alternating device-free actual-window waveform benchmark.

Runs the real native window with simulated engine IPC (live-stub.cjs), one and
four moving decks, full waves / hidden overviews / hidden main waves. Records
paint callback time, UI timer gaps, process CPU/private memory, backing scale
and raster rebuilds. Also checks the 80 waveform comparisons and saved images.

No audio or MIDI device is opened. Paint-callback rate is not presented FPS.
"""
import argparse, hashlib, json, os, pathlib, statistics, subprocess, time

STAGES = ["one-full", "one-without-overviews", "one-without-waves", "one-controls-only",
          "four-full", "four-without-overviews", "four-without-waves", "four-controls-only"]


def digest_tree(root):
    return {p.relative_to(root).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
            for p in root.rglob('*') if p.is_file()}


def run_profile(exe, folder, label):
    folder.mkdir(parents=True, exist_ok=False)
    env = {**os.environ, 'SYZYGY_NATIVE_PREVIEW_HOME': str(folder / 'profile')}
    began = time.time()
    proc = subprocess.run([str(exe), '--wave-window-profile', str(folder / 'native.json')],
                          env=env, timeout=180, capture_output=True, text=True)
    if not (folder / 'native.json').is_file():
        raise SystemExit(f'{label} produced no native.json (exit {proc.returncode}): {proc.stderr[-500:]}')
    result = json.loads((folder / 'native.json').read_text(encoding='utf-8'))
    if result.get('status') != 'PASS':
        raise SystemExit(f'{label} profile failed: {result.get("message")}')
    (folder / 'stdout.txt').write_text(proc.stdout, encoding='utf-8')
    (folder / 'stderr.txt').write_text(proc.stderr, encoding='utf-8')
    return {'label': label, 'folder': folder, 'wallSeconds': time.time() - began, 'result': result}


def paint_stats(stage, part, deck_key='decks'):
    rows = []
    for deck in stage[part][deck_key]:
        if deck.get('paintsPerSecond') is None:
            continue
        stats = deck.get('paintCallbackDurationMs') or {}
        rows.append(stats)
    return rows


def summarise_run(record):
    result = record['result']
    rows = {}
    for stage in result['stages']:
        mains = paint_stats(stage, 'mainWaveforms')
        overviews = paint_stats(stage, 'overviews')
        resource = stage.get('resourceSummary', {})
        rows[stage['name']] = {
            'label': record['label'],
            'foreground': stage.get('foreground'),
            'backingScale': stage.get('backingScale'),
            'mainPaintP50Sum': sum((x.get('p50') or 0) for x in mains),
            'mainPaintP95Sum': sum((x.get('p95') or 0) for x in mains),
            'mainPaintMax': max([x.get('maximum') or 0 for x in mains], default=0),
            'overviewPaintP95Sum': sum((x.get('p95') or 0) for x in overviews),
            'mainRasterRebuilds': sum(deck.get('mainRasterRebuilds', 0) for deck in stage['decks']),
            'overviewRasterRebuilds': sum(deck.get('overviewRasterRebuilds', 0) for deck in stage['decks']),
            'callbackGapP95Ms': stage['callbackGaps'].get('p95Ms'),
            'callbackGapMaxMs': stage['callbackGaps'].get('maxMs'),
            'guiCpuMean': (resource.get('guiProcessCpuMean') or {}).get('mean'),
            'wholeCpuMean': (resource.get('wholeProcessCpuMean') or {}).get('mean'),
            'guiPrivateMean': (resource.get('guiProcessPrivateCommit') or {}).get('mean'),
            'guiPrivateMax': (resource.get('guiProcessPrivateCommit') or {}).get('maximum'),
            'wholePrivateMean': (resource.get('wholeProcessPrivateCommit') or {}).get('mean'),
            'booth': stage.get('booth'),
            'decks': [{'deck': d['deck'], 'playing': d['playing'], 'wave': d['wave']}
                      for d in stage['decks']],
        }
    return rows


def median_rows(runs):
    summary = {}
    for label in ('baseline', 'candidate'):
        label_runs = [r for r in runs if r['label'] == label]
        if not label_runs:
            continue
        rows = [summarise_run(r) for r in label_runs]
        label_summary = {}
        for stage in STAGES:
            values = [row[stage] for row in rows if stage in row]
            def med(key):
                data = [v[key] for v in values if v.get(key) is not None]
                return statistics.median(data) if data else None
            label_summary[stage] = {
                'runs': len(values),
                'foreground': [v.get('foreground') for v in values],
                'mainPaintP50Sum': med('mainPaintP50Sum'),
                'mainPaintP95Sum': med('mainPaintP95Sum'),
                'overviewPaintP95Sum': med('overviewPaintP95Sum'),
                'mainRasterRebuilds': med('mainRasterRebuilds'),
                'callbackGapP95Ms': med('callbackGapP95Ms'),
                'callbackGapMaxMs': med('callbackGapMaxMs'),
                'guiCpuMean': med('guiCpuMean'),
                'guiPrivateMean': med('guiPrivateMean'),
                'guiPrivateMax': med('guiPrivateMax'),
                'booth': values[0].get('booth') if values else None,
            }
        summary[label] = label_summary
    return summary


def run_tests(exe, folder, label):
    folder.mkdir(parents=True, exist_ok=False)
    env = {**os.environ, 'SYZYGY_NATIVE_PREVIEW_HOME': str(folder / 'profile')}
    proc = subprocess.run([str(exe), '--wave-raster-tests', str(folder / 'raster')],
                          env=env, timeout=120, capture_output=True, text=True)
    data = json.loads((folder / 'raster' / 'result.json').read_text(encoding='utf-8'))
    images = digest_tree(folder / 'raster')
    return {'label': label, 'exit': proc.returncode, 'status': data.get('status'),
            'rows': len(data.get('rows', [])), 'rowFailures': sum(1 for r in data.get('rows', []) if not r['pass']),
            'rasterPolicy': data.get('rasterPolicy'),
            'memoryCycles': data.get('waveformCapacityCycles'),
            'imageDigests': images}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--baseline-exe', type=pathlib.Path, required=True)
    ap.add_argument('--candidate-exe', type=pathlib.Path, required=True)
    ap.add_argument('--out', type=pathlib.Path, required=True)
    ap.add_argument('--rounds', type=int, default=2)
    ap.add_argument('--skip-tests', action='store_true')
    args = ap.parse_args()
    baseline = args.baseline_exe.resolve(strict=True)
    candidate = args.candidate_exe.resolve(strict=True)
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    order = ['baseline', 'candidate', 'candidate', 'baseline']
    runs, index = [], 0
    for _ in range(args.rounds):
        for label in order:
            runs.append(run_profile(baseline if label == 'baseline' else candidate, out / f'{index:02d}-{label}', label))
            index += 1
    tests = None
    if not args.skip_tests:
        tests = [run_tests(baseline, out / 'raster-baseline', 'baseline'),
                 run_tests(candidate, out / 'raster-candidate', 'candidate')]
        base_images = tests[0]['imageDigests']
        cand_images = tests[1]['imageDigests']
        changed = [name for name in sorted(set(base_images) & set(cand_images))
                   if base_images[name] != cand_images[name]]
        missing = sorted(set(base_images) ^ set(cand_images))
        test_summary = {
            'baseline': {k: v for k, v in tests[0].items() if k != 'imageDigests'},
            'candidate': {k: v for k, v in tests[1].items() if k != 'imageDigests'},
            'changedImages': changed,
            'imageSetMismatches': missing,
            'allRowsPass': all(t['rowFailures'] == 0 for t in tests),
        }
    else:
        test_summary = None
    report = {
        'status': 'PASS',
        'scope': ('Actual visible native window, Direct2D renderer, simulated engine IPC (live-stub.cjs). '
                  'One/four moving decks at 1x; 2x actual is unavailable on this host. Paint callbacks are '
                  'renderer work, not presented FPS. No audio/MIDI device, physical listening, WAN or macOS.'),
        'baselineExeSHA256': hashlib.sha256(baseline.read_bytes()).hexdigest(),
        'candidateExeSHA256': hashlib.sha256(candidate.read_bytes()).hexdigest(),
        'order': order * args.rounds,
        'runs': [{'label': r['label'], 'folder': str(r['folder']), 'wallSeconds': r['wallSeconds'],
                  'renderer': r['result'].get('renderer'), 'backingScale': r['result'].get('backingScale')}
                 for r in runs],
        'summary': median_rows(runs),
        'tests': test_summary,
    }
    (out / 'ab-result.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps({
        'status': report['status'],
        'baselineExeSHA256': report['baselineExeSHA256'],
        'candidateExeSHA256': report['candidateExeSHA256'],
        'tests': test_summary,
    }, indent=2))
    for label in ('baseline', 'candidate'):
        print(label)
        for stage in STAGES:
            row = report['summary'].get(label, {}).get(stage)
            if not row:
                continue
            print('  {stage}: main p50/p95={p50:.3f}/{p95:.3f} ms, gaps p95={gap:.2f} ms, '
                  'rebuilds={reb}, guiCPU={cpu}, guiPrivate={mem}'.format(
                      stage=stage, p50=row['mainPaintP50Sum'] or 0, p95=row['mainPaintP95Sum'] or 0,
                      gap=row['callbackGapP95Ms'] or 0, reb=row['mainRasterRebuilds'] or 0,
                      cpu=round(row['guiCpuMean'], 3) if row['guiCpuMean'] is not None else None,
                      mem=round(row['guiPrivateMean']) if row['guiPrivateMean'] is not None else None))


if __name__ == '__main__':
    main()
