"""Run the quiet native frame workload with an isolated profile and muted mains."""
import argparse,json,os,pathlib,statistics,subprocess
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);p.add_argument('--renderer',type=int);p.add_argument('--path-painter',action='store_true');a=p.parse_args()
out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);config=out/'config.json';config.write_text(json.dumps({**({} if a.renderer is None else dict(renderer=a.renderer)), 'pathPainter':a.path_painter}))
subprocess.run([str(a.exe.resolve()),'--frame-profile',str(config),str(out/'native.json')],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/'profile')},check=True,timeout=75,creationflags=subprocess.CREATE_NO_WINDOW)
r=json.loads((out/'native.json').read_text());assert r['status']=='PASS';summary=[]
for stage in r['stages']:
 cpu=[x['cpuPercentHostCapacity'] for x in stage['resources'] if x.get('cpuPercentHostCapacity') is not None]
 gui=[p['cpuPercentHostCapacity'] for x in stage['resources'] for p in x.get('processes',[]) if p['image']=='Syzygy Native Preview.exe' and p.get('cpuPercentHostCapacity') is not None]
 mains=stage['mainWaveforms']['decks'];over=stage['overviews']['decks']
 summary.append(dict(mode=stage['mode'],foreground=stage.get('foregroundAtCheckpoint'),hostCpuMean=statistics.mean(cpu) if cpu else None,guiCpuMean=statistics.mean(gui) if gui else None,mainPaintRates=[x['paintsPerSecond'] for x in mains],mainPaintP95Ms=[x['paintCallbackDurationMs']['p95'] for x in mains],overviewPaintP95Ms=[x['paintCallbackDurationMs']['p95'] for x in over],callbackP95Ms=stage['callbackIntervalMs']['p95'],programmeAcRms=stage['programme']['acRms']))
result=dict(status='PASS',renderer=r['renderer'],pathPainter=r['pathPainter'],stages=summary,scope=r['scope']);(out/'result.json').write_text(json.dumps(result,indent=2));print(json.dumps(result,indent=2))
