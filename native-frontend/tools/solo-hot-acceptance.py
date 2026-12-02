"""Actual native hot-cue deadlines, loop audio and resolved-target identity."""
import argparse,array,base64,json,math,os,pathlib,subprocess,time,wave
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);a=p.parse_args();exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);root=pathlib.Path(__file__).resolve().parents[2]
source=out/'tone.wav';samples=array.array('h')
for i in range(24000*40):
 frequency=220 if i<12*24000 else 660 if i<14*24000 else 1100
 samples.extend((int(12000*math.sin(i*2*math.pi*frequency/24000)),int(10000*math.sin(i*2*math.pi*330/24000))))
with wave.open(str(source),'wb') as f:f.setnchannels(2);f.setsampwidth(2);f.setframerate(24000);f.writeframes(samples.tobytes())
prepared=dict(prepared=True,bpm=60.,firstBeatSec=0.,key='6A',title='Timed seek acceptance',variable=False,beats=[],threeBand=base64.b64encode(bytes([30,60,90])*6000).decode(),rgb='',hotCues=[dict(hotCue=1,timeSec=4.,comment='Start',color=dict(r=255,g=80,b=40)),dict(hotCue=2,timeSec=12.,loopTimeSec=14.,comment='Loop',color=dict(r=80,g=220,b=255))])
clients={};commands={};events={};service=None
def report(n):
 end=time.monotonic()+2
 while True:
  try:return json.loads((out/(n+'.json')).read_text(encoding='utf-8'))
  except (OSError,ValueError):
   if time.monotonic()>end:raise
   time.sleep(.005)
def deck(n):return report(n)['decks'][0]
def wait(pred,seconds=10):
 end=time.monotonic()+seconds
 while time.monotonic()<end:
  try:
   v=pred()
   if v:return v
  except (OSError,ValueError,KeyError,TypeError):pass
  time.sleep(.015)
 raise AssertionError('Timed out waiting for native timed seek')
def command(n,c):
 commands[n].append(dict(id=len(commands[n])+1,command=c));tmp=out/(n+'.tmp');tmp.write_text(json.dumps(commands[n]));end=time.monotonic()+2
 while True:
  try:os.replace(tmp,out/(n+'.commands.json'));return
  except PermissionError:
   if time.monotonic()>end:raise
   time.sleep(.005)
def launch(n,config):
 cfg=out/(n+'.config.json');cfg.write_text(json.dumps(dict(durationMs=40000,sharedTracks=True,**config)));commands[n]=[]
 clients[n]=subprocess.Popen([str(exe),'--shared-mixer-probe',str(cfg),str(out/(n+'.json'))],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(n+'-profile'))},creationflags=subprocess.CREATE_NO_WINDOW)
 wait(lambda:report(n)['audioReady'])
def capture(label):events[label]={n:report(n) for n in clients}
def load(n):command(n,dict(t='load',deck=0,source=str(source),preparation=prepared))
def q(n,on):command(n,dict(t='quantize',deck=0,on=on))
def before(n,at,low,high,label):
 rows=[]
 while True:
  r=report(n);d=r['decks'][0]
  if r['nativeNowNs']*1e-6>=at-200:break
  assert low<=d['uiPosition']<high,(label,d['uiPosition'])
  rows.append(dict(at=r['nativeNowNs']*1e-6,ui=d['uiPosition'],native=d['renderedPosition'],rawHostNs=d['rawHostNs']));time.sleep(.02)
 assert len({v['rawHostNs'] for v in rows})>=3,'Insufficient distinct pre-deadline frames';events[label]=rows

def audio(n,label,wanted):
 f=out/(n+'-capture.f32');previous=f.stat().st_mtime_ns if f.exists() else 0;stamp=report(n)['nativeNowNs'];command(n,dict(t='finish-capture',save=True))
 wait(lambda:f.exists() and f.stat().st_mtime_ns!=previous and report(n)['nativeNowNs']>stamp)
 data=array.array('f');data.frombytes(f.read_bytes());r=report(n);assert len(data)==r['capturedAudio']['frames'] and len(data)>1000 and all(math.isfinite(v) for v in data)
 scores={hz:math.hypot(sum(v*math.cos(2*math.pi*hz*j/48000) for j,v in enumerate(data)),sum(v*math.sin(2*math.pi*hz*j/48000) for j,v in enumerate(data)))/len(data) for hz in [220,660,1100]}
 events[label]=dict(report=r,scores=scores);(out/(n+'-'+label+'.f32')).write_bytes(f.read_bytes())
 if wanted==0:assert all(v==0 for v in data),(label,r['capturedAudio'])
 else:assert scores[wanted]>.02 and scores[wanted]>10*max(v for hz,v in scores.items() if hz!=wanted),(label,scores)

def safe_phase(n):
 f=deck(n)['localTransport'];origin=f['at']-f['pos']/f['rate']*1000;wait(lambda:100<(report(n)['nativeNowNs']*1e-6-origin)%1000<250)

def pending_hot(n,slot,target):
 command(n,dict(t='hot',deck=0,slot=slot));return wait(lambda:deck(n)['localPending'] if deck(n)['localPending'] and abs(deck(n)['localPending']['pos']-target)<.001 else None)

def after(n,at):wait(lambda:report(n)['nativeNowNs']*1e-6>at+350)
try:
 launch('s',dict(offlineSolo=True));load('s');wait(lambda:deck('s')['ready']);q('s',True)
 # A seek and PLAY each cancel both the queued launch and its loop geometry.
 for gesture in ['seek','play']:
  safe_phase('s');command('s',dict(t='begin-capture'));p=pending_hot('s',1,12.);wait(lambda:deck('s')['queuedStart']);capture('queuedFor'+gesture)
  command('s',dict(t=gesture,deck=0,**({'position':5.} if gesture=='seek' else {})));wait(lambda:deck('s')['localPending'] is None and not deck('s')['queuedStart']);after('s',p['at']);audio('s','cancelledBy'+gesture,0)
  assert not deck('s')['nativePlaying'] and not deck('s')['loop']['active'];capture('retiredLoopAfter'+gesture)
 q('s',False);command('s',dict(t='hot',deck=0,slot=0));wait(lambda:deck('s')['playing'] and deck('s')['nativePlaying']);command('s',dict(t='seek',deck=0,position=13.75));wait(lambda:deck('s')['renderedPosition']>14.2);command('s',dict(t='begin-capture'));time.sleep(.2);audio('s','crossRetiredLoopEnd',1100)
 command('s',dict(t='play',deck=0));wait(lambda:not deck('s')['nativePlaying']);command('s',dict(t='seek',deck=0,position=0.));q('s',True);safe_phase('s');command('s',dict(t='begin-capture'));p=pending_hot('s',0,4.);before('s',p['at'],0,1,'pausedBeforeDeadline');audio('s','pausedBeforeAudio',0);after('s',p['at']);command('s',dict(t='begin-capture'));time.sleep(.2);audio('s','pausedAfterAudio',220)
 safe_phase('s');command('s',dict(t='begin-capture'));p=pending_hot('s',1,12.);command('s',dict(t='hot',deck=0,slot=1,replace=True));before('s',p['at'],3,10,'loopBeforeDeadline');audio('s','loopBeforeAudio',220)
 wait(lambda:deck('s')['rawPosition']>14.2 and 12<=deck('s')['renderedPosition']<14);capture('loopWrappedAfterMetadataEdit')
 assert deck('s')['cueBank'][1]['timeSec']!=12.
 safe_phase('s');command('s',dict(t='begin-capture'));p=pending_hot('s',0,4.);before('s',p['at'],12,14,'exitBeforeDeadline');audio('s','exitBeforeAudio',660);after('s',p['at']);command('s',dict(t='begin-capture'));time.sleep(.2);audio('s','exitAfterAudio',220)
 # Import both associated and independent future geometry from a real room.
 service=subprocess.Popen([str(exe.parent/'node.exe'),str(root/'native-frontend/tools/room-test-service.mjs')],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=(out/'service.log').open('w'),creationflags=subprocess.CREATE_NO_WINDOW)
 url=json.loads(service.stdout.readline())['url'];launch('a',dict(service=url,mode='host',peer='aaaa',name='A'));wait(lambda:report('a')['session']['phase']=='joined');launch('b',dict(service=url,mode='join',code=report('a')['session']['room'],peer='bbbb',name='B'));wait(lambda:report('b')['session']['clockSynced'] and report('a')['session']['compatiblePeers']==1)
 load('a');wait(lambda:all(deck(n)['ready'] for n in ['a','b']));q('b',True);seed=max((v for v in report('b')['session']['deckFacts'] if v['t']=='deck-transport'),key=lambda v:v['at']);wait(lambda:100<(report('b')['session']['sessionNow']-seed['at'])%1000<250);command('b',dict(t='hot',deck=0,slot=1));f=wait(lambda:next((f for f in report('b')['session']['deckFacts'] if f['t']=='deck-loop' and (f.get('placement') or {}).get('pos')==12.),None));future=report('a')['session']['sessionNow']+1800
 command('a',dict(t='loop-edit',deck=0,state=dict(active=True,hasLoop=True,start=20.,end=24.,beats=4.,pending=None),at=future));wait(lambda:any(v['t']=='deck-loop' and v['start']==20 for v in report('b')['session']['deckFacts']));command('b',dict(t='leave-room'));wait(lambda:report('b')['session']['phase']=='offline' and deck('b')['localPending']);capture('importedFutureHotAndIndependentGeometry')
 command('b',dict(t='begin-capture'));q('b',False);command('b',dict(t='seek',deck=0,position=5.));wait(lambda:deck('b')['localPending'] is None);time.sleep(2.);audio('b','importedCancelledLaunchSilent',0)
 assert not deck('b')['nativePlaying'] and deck('b')['loop']['active'] and deck('b')['loop']['start']==20. and deck('b')['loop']['end']==24.;capture('independentGeometrySurvivesManualReplacement')
 assert all(not report(n)['errors'] and report(n)['mainsPeak']==0 for n in clients)
 (out/'result.json').write_text(json.dumps(dict(status='PASS',checks=list(events),scope='Actual Windows Solo plus Room-to-Solo recovery; native programme tones and silence, muted hardware mains; no physical latency/WAN claim'),indent=2))
except Exception as e:
 (out/'result.json').write_text(json.dumps(dict(status='FAIL',error=str(e)),indent=2));raise
finally:
 (out/'events.json').write_text(json.dumps(events,indent=2))
 failures=[]
 for n,c in clients.items():
  code=c.wait(timeout=45);r=report(n)
  if code!=0 or r['errors'] or r['mainsPeak']!=0 or r['recordingReport']['droppedFrames']!=0:failures.append(dict(client=n,exitCode=code,errors=r['errors'],recording=r['recordingReport']))
 if service:service.stdin.close();service.wait(timeout=8)
 if failures:
  (out/'result.json').write_text(json.dumps(dict(status='FAIL',cleanup=failures),indent=2));raise AssertionError(failures)
