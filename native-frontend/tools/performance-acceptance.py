"""Actual native panel/process counters during muted two-client programme audio.

The acceptance probe itself writes detailed state every 100 ms: these are NOT
clean idle performance benchmarks. No physical MIDI or clipboard is touched.
"""
import argparse, array, json, math, os, pathlib, struct, subprocess, sys, time
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path)
p.add_argument('--source-software',action='store_true',help='Use the compiled-in engine with device-free software output')
p.add_argument('--direct',action='store_true',help='Require native direct peers in the local software-audio room')
p.add_argument('--require-gpu-counter',action='store_true',help='Require a Windows GPU sample for the visible booth')
a=p.parse_args()
if a.direct and not a.source_software:p.error('--direct requires --source-software')
exe=a.exe.resolve();out=a.out.resolve();root=pathlib.Path(__file__).resolve().parents[2]
if a.source_software and (exe.parent/'syzygy-engine-x64.exe').exists():
 p.error('Use an isolated source-only runtime')
out.mkdir(parents=True,exist_ok=False)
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
def recorded_panel_window(n,start,end):
 path=out/(n+'.wav')
 with path.open('rb') as wav:
  header=wav.read(12)
  assert header[:4]==b'RIFF' and header[8:]==b'WAVE'
  while chunk:=wav.read(8):
   key,size=struct.unpack('<4sI',chunk)
   if key==b'fmt ':
    kind,channels,rate,_,width,bits=struct.unpack('<HHIIHH',wav.read(16))
    assert (kind,channels,rate,width,bits)==(3,2,48000,8,32)
    wav.seek(size-16+(size&1),1)
   elif key==b'data':
    assert size%8==0 and 0<=start<end<=size//8
    wav.seek(start*8,1)
    samples=array.array('f')
    samples.fromfile(wav,(end-start)*2)
    if sys.byteorder!='little':samples.byteswap()
    rms=math.sqrt(math.fsum(sample*sample for sample in samples)/len(samples))
    assert math.isfinite(rms) and rms>.0001
    recording=report(n)['recordingReport']
    assert recording['status']=='PASS' and recording['droppedFrames']==0
    assert recording['writtenFrames']==recording['acceptedFrames']==size//8
    return dict(rms=rms,startFrame=start,endFrame=end)
   else:wav.seek(size+(size&1),1)
 raise AssertionError(f'No data chunk in {path.name}')
def launch(n,mode,code=None):
 config=out/(n+'.config.json');config.write_text(json.dumps(dict(service=url,mode=mode,code=code,peer=n*4,name='Private diagnostic name '+n,durationMs=36000,sharedTracks=False,sourceSoftware=a.source_software,sourceDirect=a.direct)),encoding='utf-8');commands[n]=[]
 clients[n]=subprocess.Popen([str(exe),'--shared-mixer-probe',str(config),str(out/(n+'.json'))],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(n+'-profile'))},creationflags=subprocess.CREATE_NO_WINDOW)
 wait(lambda:report(n)['ready'] and report(n)['session']['phase']=='joined' and report(n)['recording'])
try:
 url=json.loads(service.stdout.readline())['url'];launch('a','host');code=report('a')['session']['room'];launch('b','join',code)
 wait(lambda:report('b')['session']['clockSynced'] and report('a')['session']['compatiblePeers']==1)
 if a.direct:wait(lambda:all(report(n)['session']['transportPath']=='direct' for n in clients))
 for n in clients:command(n,dict(t='performance-ui',action='open'))
 wait(lambda:all(perf(n)['processes']['samples']>=3 and perf(n)['processes']['cpuPercentHostCapacity'] is not None for n in clients))
 for n in clients:
  r=perf(n);q=r['processes'];rows=q['processes'];assert q['complete'] and not q['truncated']
  assert clients[n].pid in [x['pid'] for x in rows] and any('node' in x['image'] for x in rows)
  engine_child=any('engine' in x['image'] for x in rows)
  if a.source_software:
   state=report(n)
   assert state['sourceSoftware'] and not state['audioDeviceOpened'] and not engine_child
  else:
   assert len(rows)>=3 and engine_child
  assert q['privateCommittedBytes']==sum(x['privateCommittedBytes'] for x in rows)>0;assert 'workingSetBytes' not in q
  assert 0<=q['cpuPercentHostCapacity']<=100 and all(x['workingSetBytes']>0 for x in rows)
  gpu=q['gpuUtilizationPercent']
  assert gpu is None or (type(gpu) in (int,float) and 0<=gpu<=100)
  assert r['audio']['endToEndLatencyMs'] is None
  buffer_ms=r['audio']['bufferDurationMs']
  assert (a.source_software and buffer_ms is None) or (buffer_ms is not None and buffer_ms>0)
  assert r['audio']['queueDurationMs'] is None or r['audio']['queueDurationMs']>0
  text=json.dumps(r);assert code not in text and 'Private diagnostic name' not in text and str(out) not in text
  assert not any(x in r['network'] for x in ('room','peer','names','facts','deckFacts'))
  assert r['network']['roundTripMs']['count']>0 and r['network']['roundTripMs']['p50']>=0
  assert all(x['paintsPerSecond'] is None for x in r['waveforms']['decks'])
  if a.source_software:
   setup=r['network']['directSetup']
   assert set(setup)=={'enabled','libraryReady','errorStage','links'}
   assert setup['enabled'] is a.direct and setup['libraryReady'] is a.direct and not setup['errorStage']
   [link]=setup['links']
   assert set(link)=={'helloSent','helloReceived','connection'}
   assert link['helloSent'] is a.direct and link['helloReceived'] is a.direct
   if a.direct:
    connection=link['connection']
    assert set(connection)=={
     'role','localDescription','remoteDescription','localCandidates','remoteCandidates',
     'rejectedCandidates','openChannels','closeReason'}
    rejected=connection['rejectedCandidates']
    assert type(rejected) is int and rejected>=0, 'invalid rejected ICE candidate count'
    assert connection['localDescription'] and connection['remoteDescription'] and connection['openChannels']==2
    assert r['network']['transport']=='Native direct peer'
   else:
    assert link['connection'] is None and r['network']['transport']=='WebSocket application relay'
 if a.source_software:evidence['SanitizedDirectSetup']={n:perf(n)['network']['directSetup'] for n in clients}
 capture('activePanelAndProcessCounters')
 command('a',dict(t='performance-ui',action='show-booth'));wait(lambda:any(x['paintsPerSecond'] is not None and x['paintsPerSecond']>0 for x in perf('a')['waveforms']['decks']));capture('VisibleWaveformPaints')
 if a.require_gpu_counter:
  wait(lambda:perf('a')['processes']['gpuUtilizationPercent'] is not None)
  gpu=perf('a')['processes']['gpuUtilizationPercent']
  assert type(gpu) in (int,float) and 0<=gpu<=100
  capture('VisibleAppGpuCounter')
 before={n:perf(n)['network']['freshControlLatenessMs']['count'] for n in clients};time.sleep(3)
 assert all(perf(n)['network']['freshControlLatenessMs']['count']==before[n] for n in clients);capture('SnapshotRepairDoesNotCountAsFresh')
 command('a',dict(t='ui-control',path='ch0.fader',value=.613));wait(lambda:perf('b')['network']['freshControlLatenessMs']['count']>before['b']);capture('FreshDirectControlCounted')
 assert perf('a')['network']['clockJitterMs'] is None
 panel_frames={}
 if a.source_software:
  starts={n:report(n)['recordingReport']['acceptedFrames'] for n in clients}
  for n in clients:
   assert all(d['nativePlaying'] for d in report(n)['decks'])
  wait(lambda:all(report(n)['recordingReport']['acceptedFrames']>=starts[n]+24000 for n in clients))
  panel_frames={n:(starts[n],report(n)['recordingReport']['acceptedFrames']) for n in clients}
 else:
  for n in clients:command(n,dict(t='begin-capture'))
  time.sleep(.7)
  for n in clients:command(n,dict(t='finish-capture'))
  wait(lambda:all(report(n)['capturedAudio'] is not None for n in clients))
  assert all(report(n)['capturedAudio']['finite'] and report(n)['capturedAudio']['acRms']>.0001 and report(n)['mainsPeak']==0 for n in clients)
  capture('ActualNonzeroProgrammeWhilePanelOpen')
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
 if a.source_software:
  evidence['ActualNonzeroProgrammeWhilePanelOpen']={n:recorded_panel_window(n,*panel_frames[n]) for n in clients}
 result=dict(status='PASS',checks=list(evidence),sourceSoftware=a.source_software,direct=a.direct,
             scope='Two native apps on one PC; real programme taps, process counters and panel lifecycle. Probe overhead excludes clean idle benchmark claims. Clipboard read/write not exercised. No physical listening, WAN or macOS acceptance.')
 (out/'result.json').write_text(json.dumps(result,indent=2));print(json.dumps(result,indent=2))
except Exception as e:
 (out/'result.json').write_text(json.dumps(dict(status='FAIL',error=repr(e)),indent=2));raise
finally:
 (out/'events.json').write_text(json.dumps(evidence,indent=2))
 for proc in clients.values():
  if proc.poll() is None:
   try:proc.wait(timeout=45)
   except subprocess.TimeoutExpired:proc.kill();proc.wait(timeout=5)
 if service.poll() is None:service.stdin.close();service.wait(timeout=5)
