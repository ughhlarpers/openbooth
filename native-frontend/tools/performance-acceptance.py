"""Actual native panel/process counters during muted two-client programme audio.

The acceptance probe itself writes detailed state every 100 ms: these are NOT
clean idle performance benchmarks. No physical MIDI or clipboard is touched.
"""
import argparse, json, os, pathlib, subprocess, time
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);a=p.parse_args()
exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);root=pathlib.Path(__file__).resolve().parents[2]
clients={};commands={};evidence={}
service=subprocess.Popen([str(exe.parent/'node.exe'),str(root/'native-frontend/tools/room-test-service.mjs')],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=(out/'service.log').open('w'),creationflags=subprocess.CREATE_NO_WINDOW)
def report(n):
 end=time.monotonic()+2
 while True:
  try:return json.loads((out/(n+'.json')).read_text(encoding='utf-8'))
  except (OSError,json.JSONDecodeError):
   if time.monotonic()>end:raise
   time.sleep(.005)
def wait(test,seconds=12):
 end=time.monotonic()+seconds
 while time.monotonic()<end:
  try:
   v=test()
   if v:return v
  except (OSError,json.JSONDecodeError,KeyError,TypeError):pass
  time.sleep(.04)
 raise AssertionError('Timed out waiting for diagnostics acceptance')
def command(n,c):
 commands[n].append({'id':len(commands[n])+1,'command':c});path=out/(n+'.commands.json');tmp=path.with_suffix('.tmp');tmp.write_text(json.dumps(commands[n]),encoding='utf-8')
 end=time.monotonic()+2
 while True:
  try:os.replace(tmp,path);return
  except PermissionError:
   if time.monotonic()>end:raise
   time.sleep(.01)
def capture(label):evidence[label]={n:report(n) for n in clients}
def perf(n):return report(n)['performance']
def launch(n,mode,code=None):
 config=out/(n+'.config.json');config.write_text(json.dumps(dict(service=url,mode=mode,code=code,peer=n*4,name='Private diagnostic name '+n,durationMs=36000,sharedTracks=False)),encoding='utf-8');commands[n]=[]
 clients[n]=subprocess.Popen([str(exe),'--shared-mixer-probe',str(config),str(out/(n+'.json'))],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(n+'-profile'))},creationflags=subprocess.CREATE_NO_WINDOW)
 wait(lambda:report(n)['ready'] and report(n)['session']['phase']=='joined' and report(n)['recording'])
try:
 url=json.loads(service.stdout.readline())['url'];launch('a','host');code=report('a')['session']['room'];launch('b','join',code)
 wait(lambda:report('b')['session']['clockSynced'] and report('a')['session']['compatiblePeers']==1)
 for n in clients:command(n,dict(t='performance-ui',action='open'))
 wait(lambda:all(perf(n)['processes']['samples']>=3 and perf(n)['processes']['cpuPercentHostCapacity'] is not None for n in clients))
 for n in clients:
  r=perf(n);q=r['processes'];rows=q['processes'];assert q['complete'] and not q['truncated'];assert len(rows)>=3
  assert clients[n].pid in [x['pid'] for x in rows];assert any('engine' in x['image'] for x in rows) and any('node' in x['image'] for x in rows)
  assert q['privateCommittedBytes']==sum(x['privateCommittedBytes'] for x in rows)>0;assert 'workingSetBytes' not in q
  assert 0<=q['cpuPercentHostCapacity']<=100 and all(x['workingSetBytes']>0 for x in rows)
  assert q['gpuUtilizationPercent'] is None and r['audio']['endToEndLatencyMs'] is None
  assert r['audio']['bufferDurationMs']>0
  assert r['audio']['queueDurationMs'] is None or r['audio']['queueDurationMs']>0
  text=json.dumps(r);assert code not in text and 'Private diagnostic name' not in text and str(out) not in text
  assert not any(x in r['network'] for x in ('room','peer','names','facts','deckFacts'))
  assert r['network']['roundTripMs']['count']>0 and r['network']['roundTripMs']['p50']>=0
  assert all(x['paintsPerSecond'] is None for x in r['waveforms']['decks'])
 capture('activePanelAndProcessCounters')
 command('a',dict(t='performance-ui',action='show-booth'));wait(lambda:any(x['paintsPerSecond'] is not None and x['paintsPerSecond']>0 for x in perf('a')['waveforms']['decks']));capture('VisibleWaveformPaints')
 before={n:perf(n)['network']['freshControlLatenessMs']['count'] for n in clients};time.sleep(3)
 assert all(perf(n)['network']['freshControlLatenessMs']['count']==before[n] for n in clients);capture('SnapshotRepairDoesNotCountAsFresh')
 command('a',dict(t='ui-control',path='ch0.fader',value=.613));wait(lambda:perf('b')['network']['freshControlLatenessMs']['count']>before['b']);capture('FreshDirectControlCounted')
 assert perf('a')['network']['clockJitterMs'] is None
 for n in clients:command(n,dict(t='begin-capture'))
 time.sleep(.7)
 for n in clients:command(n,dict(t='finish-capture'))
 wait(lambda:all(report(n)['capturedAudio'] is not None for n in clients))
 assert all(report(n)['capturedAudio']['finite'] and report(n)['capturedAudio']['acRms']>.0001 and report(n)['mainsPeak']==0 for n in clients);capture('ActualNonzeroProgrammeWhilePanelOpen')
 command('a',dict(t='performance-ui',action='snapshot'));wait(lambda:(out/'a-performance.png').exists())
 for n in clients:command(n,dict(t='performance-ui',action='close'))
 wait(lambda:all(not report(n)['performancePolling'] and not perf(n)['processes']['sampling'] for n in clients));counts={n:perf(n)['processes']['samples'] for n in clients};time.sleep(2.2)
 assert all(perf(n)['processes']['samples']==counts[n] for n in clients);capture('HiddenPanelStopsSampling')
 for n in clients:command(n,dict(t='performance-ui',action='open'))
 wait(lambda:all(perf(n)['processes']['samples']>counts[n] for n in clients));capture('ReopenedPanel')
 for n in clients:
  for deck in range(4):command(n,dict(t='play',deck=deck))
 wait(lambda:all(not d['playing'] for n in clients for d in report(n)['decks']))
 for n in clients:
  for deck in range(4):command(n,dict(t='unload',deck=deck))
 wait(lambda:all(not d['identity'] for n in clients for d in report(n)['decks']))
 time.sleep(3);capture('PostUnloadResources')
 for n,proc in clients.items():assert proc.wait(timeout=45)==0
 assert all(not report(n)['errors'] and report(n)['mainsPeak']==0 for n in clients)
 result=dict(status='PASS',checks=list(evidence),scope='Two actual native apps and local application relay; muted real programme taps, process counters and panel lifecycle. Probe overhead excludes clean idle benchmark claims. Clipboard read/write not exercised. No physical, WAN or macOS acceptance.')
 (out/'result.json').write_text(json.dumps(result,indent=2));print(json.dumps(result,indent=2))
except Exception as e:
 (out/'result.json').write_text(json.dumps(dict(status='FAIL',error=str(e)),indent=2));raise
finally:
 (out/'events.json').write_text(json.dumps(evidence,indent=2))
 for proc in clients.values():
  if proc.poll() is None:
   try:proc.wait(timeout=45)
   except subprocess.TimeoutExpired:proc.kill();proc.wait(timeout=5)
 if service.poll() is None:service.stdin.close();service.wait(timeout=5)
