"""Actual native hot-cue deadlines, loop audio and resolved-target identity."""
import argparse,array,base64,importlib,json,math,os,pathlib,subprocess,time,urllib.request,wave
from audio_tone_presence import present,tone_presence
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);p.add_argument('--source-software',action='store_true');p.add_argument('--delayed-relay',action='store_true');a=p.parse_args();exe=a.exe.resolve();out=a.out.resolve();root=pathlib.Path(__file__).resolve().parents[2]
if a.delayed_relay and not a.source_software:p.error('--delayed-relay needs --source-software')
out.mkdir(parents=True,exist_ok=False)
source=out/'tone.wav';samples=array.array('h')
for i in range(24000*40):
 frequency=220 if i<12*24000 else 660 if i<14*24000 else 1100
 samples.extend((int(12000*math.sin(i*2*math.pi*frequency/24000)),int(10000*math.sin(i*2*math.pi*330/24000))))
with wave.open(str(source),'wb') as f:f.setnchannels(2);f.setsampwidth(2);f.setframerate(24000);f.writeframes(samples.tobytes())
prepared=dict(prepared=True,bpm=60.,firstBeatSec=0.,key='6A',title='Timed seek acceptance',variable=False,beats=[],threeBand=base64.b64encode(bytes([30,60,90])*6000).decode(),rgb='',hotCues=[dict(hotCue=1,timeSec=4.,comment='Start',color=dict(r=255,g=80,b=40)),dict(hotCue=2,timeSec=12.,loopTimeSec=14.,comment='Loop',color=dict(r=80,g=220,b=255))])
clients={};commands={};events={};landings={};programme_windows={};service=None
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
 cfg=out/(n+'.config.json');cfg.write_text(json.dumps(dict(durationMs=25000,sharedTracks=True,sourceSoftware=a.source_software,**config)));commands[n]=[]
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
   rows[n].append(dict(at=r['session']['sessionNow'],rendered=d['renderedPosition'],ui=d['uiPosition'],raw=d['rawPosition'],rawHostNs=d['rawHostNs'],recordingFrame=r['recordingReport']['acceptedFrames']))
  time.sleep(.02)
 assert all(len({x['rawHostNs'] for x in v})>=3 for v in rows.values()),'Insufficient distinct pre-deadline frames'
 events[label]=rows
def hot(n,slot,target):
 seq=last_seq(n);command(n,dict(t='hot',deck=0,slot=slot));return wait(lambda:fact_for(n,target,seq))
def safe_phase(n):
 r=report(n);f=max((v for v in r['session']['deckFacts'] if v['t']=='deck-transport'),key=lambda v:v['at']);origin=f['at']-f['pos']/f['rate']*1000
 wait(lambda:100<(report(n)['session']['sessionNow']-origin)%1000<250)
def landing(fact,label):
 target=fact['placement']['pos']
 estimates={}
 def observe():
  for n in clients.keys()-estimates.keys():
   r=report(n);d=r['decks'][0]
   if not (d['nativePlaying'] and 0<d['rawHostNs'] and abs(d['rawHostNs']-r['nativeNowNs'])<250_000_000
           and target<=d['rawPosition']<target+.8):continue
   position_session_ms=r['session']['sessionNow']+(d['rawHostNs']-r['nativeNowNs'])/1e6
   estimates[n]=position_session_ms-(d['rawPosition']-target)*1000/d['rate']-fact['at']
  return len(estimates)==len(clients)
 wait(observe)
 assert all(abs(value)<=50 for value in estimates.values()),(label,estimates)
 landings[label]=estimates
def record_window(label,wanted,before=None):
 frames=4800
 if before:
  ends={n:events[before][n][-1]['recordingFrame'] for n in clients}
 else:
  ends={n:report(n)['recordingReport']['acceptedFrames']+frames for n in clients}
  wait(lambda:all(report(n)['recordingReport']['acceptedFrames']>=ends[n] for n in clients))
 programme_windows[label]=(wanted,{n:(end-frames,end) for n,end in ends.items()})
def check_recordings():
 read_pcm=importlib.import_module('mixed-analysis-playback-acceptance').pcm_chunk
 for n in clients:command(n,dict(t='finish-probe'))
 for n,process in clients.items():
  assert process.wait(timeout=20)==0
  r=report(n);rec=r['recordingReport'];pcm=read_pcm(out/(n+'.wav'))
  assert r['status']=='CAPTURED' and rec['status']=='PASS' and rec['droppedFrames']==0
  assert len(pcm)//2==rec['acceptedFrames']==rec['writtenFrames']
  for label,(wanted,bounds) in programme_windows.items():
   start,end=bounds[n]
   assert 0<=start<end<=len(pcm)//2
   left=pcm[2*start:2*end:2]
   if wanted is None:
    assert not any(left),(label,n,'Expected silence before launch')
   else:
    measured=tone_presence(left)
    assert present(measured,wanted),(label,n,measured)
  events.setdefault('programmeFrames',{})[n]=len(pcm)//2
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
 fixture_args=['--delayed-relay','--metrics'] if a.delayed_relay else []
 service=subprocess.Popen([str(exe.parent/'node.exe'),str(root/'native-frontend/tools/room-test-service.mjs'),*fixture_args],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=(out/'service.log').open('w'),creationflags=subprocess.CREATE_NO_WINDOW)
 fixture=json.loads(service.stdout.readline());url=fixture['url'];launch('a',dict(service=url,mode='host',peer='aaaa',name='A'));wait(lambda:report('a')['session']['phase']=='joined')
 launch('b',dict(service=url,mode='join',code=report('a')['session']['room'],peer='bbbb',name='B'));wait(lambda:report('b')['session']['clockSynced'] and report('a')['session']['compatiblePeers']==1)
 load('a');wait(lambda:all(deck(n)['ready'] for n in clients))
 if a.source_software:command('b',dict(t='ui-control',path='ch0.fader',value=1))
 q('b',True);safe_phase('b')
 if not a.source_software:
  for n in clients:command(n,dict(t='begin-capture'))
 f=hot('b',0,4.);events['pausedLaunchFact']=f;assert not f['placement']['launch'] and not f['placement']['seamless']
 before(f['at'],0,1,'pausedBeforeDeadline')
 if a.source_software:
  record_window('pausedBeforeAudio',None,before='pausedBeforeDeadline')
  landing(f,'pausedLaunch')
 else:
  for n in clients:command(n,dict(t='finish-capture',save=True))
  wait(lambda:all(report(n)['capturedAudio'] for n in clients));capture('pausedBeforeAudio')
  assert all(report(n)['capturedAudio']['finite'] and report(n)['capturedAudio']['frames']>1000 and report(n)['capturedAudio']['rms']==0 for n in clients),'Programme audio started before the paused launch deadline'
 wait(lambda:all(report(n)['session']['sessionNow']>f['at']+100 and 4<=deck(n)['renderedPosition']<8 for n in clients));capture('pausedAfterDeadline')
 if a.source_software:record_window('pausedAfterAudio',220)
 else:
  for n in clients:command(n,dict(t='begin-capture'))
  time.sleep(.2);captured_tones('pausedAfterAudio',220)
 safe_phase('b');f=hot('b',1,12.);events['hotLoopFact']=f;assert f['active'] and f['placement']['seamless']
 # Editing metadata after submission cannot change the already resolved target.
 command('a',dict(t='cue-edit',deck=0,slot=1,cue=dict(timeSec=18.,comment='Changed after trigger',color=dict(r=100,g=200,b=100))))
 before(f['at'],3,10,'hotLoopBeforeDeadline')
 if a.source_software:landing(f,'hotLoop')
 wait(lambda:all(12<=deck(n)['renderedPosition']<14 for n in clients));wait(lambda:all(deck(n)['rawPosition']>14.2 and 12<=deck(n)['renderedPosition']<14 for n in clients));capture('hotLoopWrapped')
 safe_phase('b')
 if not a.source_software:
  for n in clients:command(n,dict(t='begin-capture'))
 f=hot('a' if a.source_software else 'b',0,4.);events['exitLoopFact']=f;assert not f['active'];before(f['at'],12,14,'normalCueBeforeDeadline')
 if a.source_software:
  record_window('loopAudioBeforeExit',660,before='normalCueBeforeDeadline')
  landing(f,'leaveHotLoop')
 else:captured_tones('loopAudioBeforeExit',660)
 assert all(12<=row['ui']<14 for rows in events['normalCueBeforeDeadline'].values() for row in rows),'UI stopped showing the current loop before its deadline'
 wait(lambda:all(4<=deck(n)['renderedPosition']<8 for n in clients));capture('normalCueExitedLoop')
 if a.source_software:record_window('normalCueAudioAfterExit',220)
 else:
  for n in clients:command(n,dict(t='begin-capture'))
  time.sleep(.2);captured_tones('normalCueAudioAfterExit',220)
 future=report('a')['session']['sessionNow']+1800;command('a',dict(t='scheduled-transport',deck=0,pos=25.,rate=1.,playing=True,launch=False,seamless=False,ramp=False,at=future));wait(lambda:any(v['t']=='deck-transport' and abs(v['at']-future)<.01 for v in report('b')['session']['deckFacts']))
 q('b',False);f=hot('b',0,4.);assert f['retireTargets'];wait(lambda:report('b')['session']['sessionNow']>future+350);capture('hotRetiresOtherAuthor');assert all(deck(n)['renderedPosition']<10 for n in clients)
 assert all(not report(n)['errors'] and (a.source_software or report(n)['mainsPeak']==0) for n in clients)
 if a.source_software:check_recordings()
 result=dict(status='PASS',checks=list(events),scope='Two native Windows clients, hardware mains muted; no WAN')
 if a.source_software:
  assert all(report(n)['sourceSoftware'] is True and report(n)['audioDeviceOpened'] is False for n in clients)
  result.update(scope='Two native Windows clients, source-engine software on loopback',estimatedLandingErrorMs=landings,
                verifiedProgrammeWindows=list(programme_windows),recordedFrames=events['programmeFrames'])
 if a.delayed_relay:
  req=urllib.request.Request(url+'/v1/metrics',headers={'Authorization':'Bearer '+fixture['metricsToken']})
  with urllib.request.urlopen(req,timeout=5) as response:metrics=json.load(response)
  assert metrics['network']['delayed']>0 and metrics['traffic']['binaryRelayPayloadBytes']>0
  result['relayTestNetwork']={**fixture['testNetwork'],**metrics['network']}
 (out/'result.json').write_text(json.dumps(result,indent=2))
except Exception as e:
 (out/'result.json').write_text(json.dumps(dict(status='FAIL',error=str(e),estimatedLandingErrorMs=landings),indent=2));raise
finally:
 (out/'events.json').write_text(json.dumps(events,indent=2))
 for c in clients.values():c.wait(timeout=35)
 if service:service.stdin.close();service.wait(timeout=8)
