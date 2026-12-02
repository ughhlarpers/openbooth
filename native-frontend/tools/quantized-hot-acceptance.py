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
 cfg=out/(n+'.config.json');cfg.write_text(json.dumps(dict(durationMs=25000,sharedTracks=True,**config)));commands[n]=[]
 clients[n]=subprocess.Popen([str(exe),'--shared-mixer-probe',str(cfg),str(out/(n+'.json'))],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(n+'-profile'))},creationflags=subprocess.CREATE_NO_WINDOW)
 wait(lambda:report(n)['audioReady'])
def capture(label):events[label]={n:report(n) for n in clients}
def load(n):command(n,dict(t='load',deck=0,source=str(source),preparation=prepared))
def q(n,on):command(n,dict(t='quantize',deck=0,on=on))
def fact_for(n,target,after):
 return next((f for f in report(n)['session']['deckFacts'] if f['t']=='deck-loop' and f['peer']==n*4 and f['seq']>after and (f.get('placement') or {}).get('pos')==target),None)
def last_seq(n):return max((f['seq'] for f in report(n)['session']['deckFacts'] if f['peer']==n*4),default=0)
def before(at,low,high,label):
 rows={n:[] for n in clients}
 while True:
  rs={n:report(n) for n in clients}
  if max(r['session']['sessionNow'] for r in rs.values())>=at-200:break
  for n,r in rs.items():
   d=r['decks'][0]
   if label not in ['pausedBeforeDeadline','normalCueBeforeDeadline']:assert low<=d['renderedPosition']<high,(label,n,'native',d['renderedPosition'])
   if label!='normalCueBeforeDeadline':assert low<=d['uiPosition']<high,(label,n,'UI',d['uiPosition'])
   rows[n].append(dict(at=r['session']['sessionNow'],rendered=d['renderedPosition'],ui=d['uiPosition'],raw=d['rawPosition'],rawHostNs=d['rawHostNs']))
  time.sleep(.02)
 assert all(len({x['rawHostNs'] for x in v})>=3 for v in rows.values()),'Insufficient distinct pre-deadline frames'
 events[label]=rows
def hot(n,slot,target):
 seq=last_seq(n);command(n,dict(t='hot',deck=0,slot=slot));return wait(lambda:fact_for(n,target,seq))
def safe_phase(n):
 r=report(n);f=max((v for v in r['session']['deckFacts'] if v['t']=='deck-transport'),key=lambda v:v['at']);origin=f['at']-f['pos']/f['rate']*1000
 wait(lambda:100<(report(n)['session']['sessionNow']-origin)%1000<250)
def captured_tones(label,wanted):
 previous={n:((out/(n+'-capture.f32')).stat().st_mtime_ns,report(n)['nativeNowNs']) for n in clients}
 for n in clients:command(n,dict(t='finish-capture',save=True))
 wait(lambda:all((out/(n+'-capture.f32')).stat().st_mtime_ns!=previous[n][0] and report(n)['nativeNowNs']>previous[n][1] for n in clients));capture(label)
 scores={}
 for n in clients:
  data=array.array('f');data.frombytes((out/(n+'-capture.f32')).read_bytes());assert len(data)>1000 and len(data)==report(n)['capturedAudio']['frames'],'Capture export appended old samples'
  score={f:math.hypot(sum(v*math.cos(2*math.pi*f*i/48000) for i,v in enumerate(data)),sum(v*math.sin(2*math.pi*f*i/48000) for i,v in enumerate(data)))/len(data) for f in [220,660,1100]}
  scores[n]=score;assert score[wanted]>.02 and score[wanted]>10*max(v for f,v in score.items() if f!=wanted),(label,n,score)
 events[label+'Tones']=scores
try:
 service=subprocess.Popen([str(exe.parent/'node.exe'),str(root/'native-frontend/tools/room-test-service.mjs')],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=(out/'service.log').open('w'),creationflags=subprocess.CREATE_NO_WINDOW)
 url=json.loads(service.stdout.readline())['url'];launch('a',dict(service=url,mode='host',peer='aaaa',name='A'));wait(lambda:report('a')['session']['phase']=='joined')
 launch('b',dict(service=url,mode='join',code=report('a')['session']['room'],peer='bbbb',name='B'));wait(lambda:report('b')['session']['clockSynced'] and report('a')['session']['compatiblePeers']==1)
 load('a');wait(lambda:all(deck(n)['ready'] for n in clients));q('b',True);safe_phase('b')
 for n in clients:command(n,dict(t='begin-capture'))
 f=hot('b',0,4.);events['pausedLaunchFact']=f;assert not f['placement']['launch'] and not f['placement']['seamless']
 before(f['at'],0,1,'pausedBeforeDeadline')
 for n in clients:command(n,dict(t='finish-capture',save=True))
 wait(lambda:all(report(n)['capturedAudio'] for n in clients));capture('pausedBeforeAudio')
 assert all(report(n)['capturedAudio']['finite'] and report(n)['capturedAudio']['frames']>1000 and report(n)['capturedAudio']['rms']==0 for n in clients),'Programme audio started before the paused launch deadline'
 wait(lambda:all(report(n)['session']['sessionNow']>f['at']+100 and 4<=deck(n)['renderedPosition']<8 for n in clients));capture('pausedAfterDeadline')
 for n in clients:command(n,dict(t='begin-capture'))
 time.sleep(.2);captured_tones('pausedAfterAudio',220)
 safe_phase('b');f=hot('b',1,12.);events['hotLoopFact']=f;assert f['active'] and f['placement']['seamless']
 # Editing metadata after submission cannot change the already resolved target.
 command('a',dict(t='cue-edit',deck=0,slot=1,cue=dict(timeSec=18.,comment='Changed after trigger',color=dict(r=100,g=200,b=100))))
 before(f['at'],3,10,'hotLoopBeforeDeadline');wait(lambda:all(12<=deck(n)['renderedPosition']<14 for n in clients));wait(lambda:all(deck(n)['rawPosition']>14.2 and 12<=deck(n)['renderedPosition']<14 for n in clients));capture('hotLoopWrapped')
 safe_phase('b')
 for n in clients:command(n,dict(t='begin-capture'))
 f=hot('b',0,4.);events['exitLoopFact']=f;assert not f['active'];before(f['at'],12,14,'normalCueBeforeDeadline');captured_tones('loopAudioBeforeExit',660)
 assert all(12<=row['ui']<14 for rows in events['normalCueBeforeDeadline'].values() for row in rows),'UI stopped showing the current loop before its deadline'
 wait(lambda:all(4<=deck(n)['renderedPosition']<8 for n in clients));capture('normalCueExitedLoop')
 for n in clients:command(n,dict(t='begin-capture'))
 time.sleep(.2);captured_tones('normalCueAudioAfterExit',220)
 future=report('a')['session']['sessionNow']+1800;command('a',dict(t='scheduled-transport',deck=0,pos=25.,rate=1.,playing=True,launch=False,seamless=False,ramp=False,at=future));wait(lambda:any(v['t']=='deck-transport' and abs(v['at']-future)<.01 for v in report('b')['session']['deckFacts']))
 q('b',False);f=hot('b',0,4.);assert f['retireTargets'];wait(lambda:report('b')['session']['sessionNow']>future+350);capture('hotRetiresOtherAuthor');assert all(deck(n)['renderedPosition']<10 for n in clients)
 assert all(not report(n)['errors'] and report(n)['mainsPeak']==0 for n in clients)
 (out/'result.json').write_text(json.dumps(dict(status='PASS',checks=list(events),scope='Two actual Windows native clients; hardware mains muted; no physical latency or WAN claim'),indent=2))
except Exception as e:
 (out/'result.json').write_text(json.dumps(dict(status='FAIL',error=str(e)),indent=2));raise
finally:
 (out/'events.json').write_text(json.dumps(events,indent=2))
 for c in clients.values():c.wait(timeout=35)
 if service:service.stdin.close();service.wait(timeout=8)
