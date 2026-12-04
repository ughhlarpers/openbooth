"""Actual native shared jog/nudge/scratch controls; silent isolated relay."""
import argparse,array,base64,json,math,os,pathlib,shutil,struct,subprocess,tempfile,time,wave
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);p.add_argument('--scenario',choices=['basic','lifecycle'],default='basic');p.add_argument('--source-software',action='store_true',help='Use the source engine with no audio device');a=p.parse_args();exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);root=pathlib.Path(__file__).resolve().parents[2]
source_options={'sourceSoftware':True,'sourceDirect':False} if a.source_software else {}
if a.source_software and exe.with_name('syzygy-engine-x64.exe').exists():
 p.error('Use a source-only executable to verify the source engine')
paused_audio_frames={}
source=out/'jog-track.wav';samples=array.array('h')
for i in range(24000*40):
 t=i/24000;v=int(16000*(.5*math.sin(2*math.pi*220*t)+.2*math.sin(2*math.pi*660*t)));samples.extend((v,int(v*.8)))
with wave.open(str(source),'wb') as f:f.setnchannels(2);f.setsampwidth(2);f.setframerate(24000);f.writeframes(samples.tobytes())
prepared={'prepared':True,'bpm':120.,'firstBeatSec':0.,'key':'6A','title':'Jog acceptance','variable':False,'beats':[],'threeBand':base64.b64encode(bytes([30,60,90])*100).decode(),'rgb':'','hotCues':[]}
service=subprocess.Popen([str(exe.parent/'node.exe'),str(root/'native-frontend/tools/room-test-service.mjs')],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=(out/'service.log').open('w'),creationflags=subprocess.CREATE_NO_WINDOW);clients={};commands={};evidence={}
def report(n):
 end=time.monotonic()+2
 while True:
  try:return json.loads((out/(n+'.json')).read_text())
  except (OSError,json.JSONDecodeError):
   if time.monotonic()>end:raise
   time.sleep(.005)
def d(n):return report(n)['decks'][0]
def j(n):return report(n)['jogRuntime'][0]
def state(n):return report(n)['session']
def wait(test,seconds=10):
 end=time.monotonic()+seconds
 while time.monotonic()<end:
  try:
   v=test()
   if v:return v
  except (OSError,json.JSONDecodeError,KeyError,TypeError):pass
  time.sleep(.025)
 raise AssertionError('Timed out waiting for actual native jog')
def command(n,c):
 commands[n].append({'id':len(commands[n])+1,'command':c});p=out/(n+'.commands.json');tmp=p.with_suffix('.tmp');tmp.write_text(json.dumps(commands[n]));end=time.monotonic()+2
 while True:
  try:os.replace(tmp,p);return
  except PermissionError:
   if time.monotonic()>end:raise
   time.sleep(.01)
def launch(n,mode,code=None,duration=None):
 if duration is None:duration=45000 if a.scenario=='basic' else 58000
 config=out/(n+'.config.json');config.write_text(json.dumps({'service':url,'mode':mode,'code':code,'peer':n*4,'name':n,'durationMs':duration,'sharedTracks':True,**source_options}));commands[n]=[];clients[n]=subprocess.Popen([str(exe),'--shared-mixer-probe',str(config),str(out/(n+'.json'))],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(n+'-profile'))},creationflags=subprocess.CREATE_NO_WINDOW);wait(lambda:report(n)['audioReady'] and report(n)['recording'] and state(n)['phase']=='joined')
def capture(label,seconds=.6,steady=True,names=('a','b')):
 rows=[];end=time.monotonic()+seconds
 while time.monotonic()<end:
  rs={n:report(n) for n in names};points={};good=True
  for n,r in rs.items():
   deck=r['decks'][0];at=r['session']['sessionNow']+(deck['rawHostNs']-r['nativeNowNs'])/1e6 if deck['playing'] else deck['sessionAtPosition'];anchor=deck['transportAtNow'];good&=bool(anchor) and at>=anchor['at']
   points[n]={'at':at,'source':'raw frame' if deck['playing'] else 'global paused position','raw':deck['rawPosition'] if deck['playing'] else deck['position'],'rate':deck['rate'] if deck['playing'] else 0.,'ui':deck['uiPosition'],'nativeJogging':deck['nativeJogging'],'playing':deck['nativePlaying'],'runtime':r['jogRuntime'][0],'transport':anchor,'nativeAnchor':deck['nativeAnchor']}
  at=max(v['at'] for v in points.values());pa={n:v['raw']+(at-v['at'])*v['rate']/1000 for n,v in points.items()};rows.append({'at':at,'eligible':good,'differenceMs':(max(pa.values())-min(pa.values()))*1000,'samples':points});time.sleep(.1)
 evidence[label]=rows
 if steady:
  eligible=[r for r in rows if r['eligible']];assert eligible and max(r['differenceMs'] for r in eligible)<25,(label,rows)
 return rows
def settled(n):return not j(n)['active'] and not j(n)['settling'] and not d(n)['nativeJogging']
def release(owner,previous,names=('a','b')):
 command(owner,{'t':'jog-release','deck':0});wait(lambda:j(owner)['landings']>previous and all(settled(n) for n in names));time.sleep(.35)
try:
 url=json.loads(service.stdout.readline())['url'];launch('a','host');launch('b','join',state('a')['room']);wait(lambda:state('b')['clockSynced'] and state('a')['compatiblePeers']==1)
 command('a',{'t':'load','deck':0,'source':str(source),'preparation':prepared});wait(lambda:all(d(n)['ready'] for n in clients));command('a',{'t':'seek','deck':0,'position':5.});wait(lambda:all(abs(d(n)['position']-5)<.01 for n in clients));command('a',{'t':'play','deck':0});wait(lambda:all(d(n)['nativePlaying'] for n in clients));time.sleep(.4);capture('baseline')
 if a.scenario=='basic':
  before=j('a')['landings'];command('a',{'t':'nudge','deck':0,'direction':1,'down':True});wait(lambda:all(j(n)['active'] and j(n)['owner']=='aaaa' and d(n)['nativeJogging'] for n in clients));capture('positiveNudge',.8,False);release('a',before);capture('positiveLanding')
  before=j('b')['landings'];command('b',{'t':'nudge','deck':0,'direction':-1,'down':True,'fine':True});command('b',{'t':'nudge','deck':0,'direction':-1,'down':False,'fine':True});wait(lambda:j('b')['landings']>before and all(settled(n) for n in clients));time.sleep(.35);capture('fineTapLanding')
  before=j('a')['landings'];command('a',{'t':'jog-input','deck':0,'hand':0.,'scratch':True,'held':True});wait(lambda:all(j(n)['active'] and d(n)['nativeJogging'] for n in clients));time.sleep(.35);held=capture('stationaryHold',1.3,False)
  for n in clients:assert abs(held[-1]['samples'][n]['raw']-held[0]['samples'][n]['raw'])<.025 and j(n)['timeouts']==0
  command('a',{'t':'jog-input','deck':0,'hand':1.2,'scratch':True,'held':True});time.sleep(.2);forward=capture('scratchForward',.5,False)
  command('a',{'t':'jog-input','deck':0,'hand':-.8,'scratch':True,'held':True});time.sleep(.25);back=capture('scratchReverse',.6,False)
  for n in clients:
   assert forward[-1]['samples'][n]['raw']-forward[0]['samples'][n]['raw']>.05,(n,'No forward movement')
   assert back[-1]['samples'][n]['raw']-back[0]['samples'][n]['raw']<-.05,(n,'No backward movement')
  release('a',before);capture('scratchLanding')
  command('a',{'t':'play','deck':0});wait(lambda:all(not d(n)['nativePlaying'] for n in clients));before=j('b')['landings'];command('b',{'t':'jog-input','deck':0,'hand':.8,'scratch':True,'held':True});wait(lambda:all(j(n)['active'] and d(n)['nativeJogging'] for n in clients))
  if a.source_software:
   first={n:report(n)['recordingReport']['acceptedFrames'] for n in clients}
   paused=capture('pausedScratch',.8,False)
   paused_audio_frames={n:(first[n],report(n)['recordingReport']['acceptedFrames']) for n in clients}
   for n in clients:
    deck=d(n)
    assert not deck['playing'] and not deck['nativePlaying']
    assert paused[-1]['samples'][n]['ui']>paused[0]['samples'][n]['ui']+.05
    assert abs(deck['rawPosition']-deck['position'])<.002,(n,deck)
    assert deck['rawHostNs']>0,(n,deck)
  else:
   for n in clients:command(n,{'t':'begin-capture'})
   paused=capture('pausedScratch',.8,False)
   for n in clients:command(n,{'t':'finish-capture'})
   wait(lambda:all(report(n)['capturedAudio'] is not None for n in clients))
   for n in clients:assert not d(n)['playing'] and report(n)['capturedAudio']['finite'] and report(n)['capturedAudio']['acRms']>1e-4 and paused[-1]['samples'][n]['ui']>paused[0]['samples'][n]['ui']+.05
   evidence['pausedAudio']={n:report(n)['capturedAudio'] for n in clients}
  release('b',before);capture('pausedLanding')
 else:
  # A newer hand supersedes an older held input; its old release stays harmless.
  command('a',{'t':'jog-input','deck':0,'hand':0.,'scratch':True,'held':True});wait(lambda:all(j(n)['active'] and d(n)['nativeJogging'] for n in ('a','b')))
  command('b',{'t':'jog-input','deck':0,'hand':1.,'scratch':True,'held':True});wait(lambda:all(j(n)['owner']=='bbbb' and j(n)['active'] for n in ('a','b')));before=j('b')['landings'];command('a',{'t':'jog-release','deck':0});time.sleep(.25);assert all(j(n)['owner']=='bbbb' and j(n)['active'] for n in ('a','b'));capture('competingHands',.4,False);release('b',before);capture('contentionLanding')
  # A delayed native anchor from the first release must not land the new touch.
  before=j('a')['landings'];command('a',{'t':'jog-input','deck':0,'hand':1.,'scratch':True,'held':True});command('a',{'t':'jog-release','deck':0});command('a',{'t':'jog-input','deck':0,'hand':-.7,'scratch':True,'held':True});wait(lambda:all(j(n)['owner']=='aaaa' and j(n)['active'] and d(n)['nativeJogging'] for n in ('a','b')));time.sleep(.5);assert j('a')['landings']==before;capture('rapidRetouch',.4,False);release('a',before);capture('retouchLanding')
  # Adding a future action cannot replay the current line and release a hand now.
  command('b',{'t':'jog-input','deck':0,'hand':0.,'scratch':True,'held':True});wait(lambda:all(j(n)['active'] and d(n)['nativeJogging'] for n in ('a','b')));time.sleep(.2);held={n:d(n)['position'] for n in ('a','b')};at=state('a')['sessionNow']+1000;command('a',{'t':'scheduled-transport','deck':0,'pos':8.,'playing':True,'at':at});time.sleep(.15);pending=capture('futureWhileHeld',.35,False)
  assert all(v['nativeJogging'] and v['runtime']['active'] and abs(v['ui']-held[n])<.08 for row in pending for n,v in row['samples'].items()),pending
  wait(lambda:all(settled(n) and d(n)['position']>8. for n in ('a','b')));time.sleep(.3);capture('futureLanding')
  command('a',{'t':'loop-edit','deck':0,'state':{'active':True,'hasLoop':True,'start':4.,'end':6.,'beats':4.,'pending':None}});wait(lambda:all(d(n)['loopAtNow'] and d(n)['loopAtNow']['active'] for n in ('a','b')));before=j('a')['landings'];command('a',{'t':'jog-input','deck':0,'hand':-.8,'scratch':True,'held':True});wait(lambda:all(j(n)['active'] for n in ('a','b')));capture('loopScratch',.6,False);release('a',before);capture('loopLanding')
  # Receiver cold restart must restore the hand checkpoint, not an old raw line.
  before=j('a')['landings'];command('a',{'t':'jog-input','deck':0,'hand':0.,'scratch':True,'held':True});wait(lambda:all(j(n)['active'] and d(n)['nativeJogging'] for n in ('a','b')));time.sleep(.3);point=d('a')['position'];command('b',{'t':'restart-audio'});wait(lambda:not report('b')['audioReady']);wait(lambda:report('b')['audioReady'] and d('b')['ready'] and j('b')['active'] and d('b')['nativeJogging']);time.sleep(.4);cold=capture('coldHeldRecovery',1.1,False)
  assert all(v['runtime']['active'] and v['nativeJogging'] and abs(v['ui']-point)<.02 for row in cold for v in row['samples'].values()),cold
  assert j('b')['checkpoints']>=1;release('a',before);capture('coldLanding')
  if a.source_software:
   # With transport paused, the receiver has no playing-deck servo samples.
   # The owner still needs to advertise the current held platter position.
   command('a',{'t':'play','deck':0})
   wait(lambda:all(not d(n)['nativePlaying'] for n in ('a','b')))
   before=j('a')['landings']
   command('a',{'t':'jog-input','deck':0,'hand':1.,'scratch':True,'held':True})
   wait(lambda:all(j(n)['active'] and d(n)['nativeJogging'] for n in ('a','b')))
   time.sleep(.3)
   command('a',{'t':'jog-input','deck':0,'hand':0.,'scratch':True,'held':True})
   wait(lambda:all(j(n)['hand']==0. and d(n)['nativeJogging'] for n in ('a','b')))
   time.sleep(.35)
   checkpoint=d('a')['position']
   previous_checkpoints=j('b')['checkpoints']
   command('b',{'t':'restart-audio'})
   wait(lambda:not report('b')['audioReady'])
   wait(lambda:report('b')['audioReady'] and d('b')['ready'] and j('b')['active'] and d('b')['nativeJogging'])
   wait(lambda:j('b')['checkpoints']>previous_checkpoints)
   restored=capture('coldPausedPlatterRecovery',.6,False)
   assert all(not row['samples'][n]['playing'] and row['samples'][n]['nativeJogging']
              and abs(row['samples'][n]['ui']-checkpoint)<.025
              for row in restored for n in ('a','b')),restored
   release('a',before)
   capture('coldPausedLanding')
   command('a',{'t':'play','deck':0})
   wait(lambda:all(d(n)['nativePlaying'] for n in ('a','b')))
  # Ending a hand during authority clock priming must be local and eventually shared.
  before=j('a')['landings'];timeouts=j('b')['timeouts'];command('a',{'t':'jog-input','deck':0,'hand':0.,'scratch':True,'held':True});wait(lambda:all(j(n)['active'] for n in ('a','b')));command('a',{'t':'handoff','peer':'bbbb'});wait(lambda:state('b')['authority']=='bbbb');command('a',{'t':'jog-release','deck':0});wait(lambda:j('a')['landings']>before and all(settled(n) for n in ('a','b')));time.sleep(.35);capture('handoffRelease');assert j('b')['timeouts']==timeouts,'Handoff release waited for lease expiry'
  # If the source disappears, the surviving authority resolves its native release.
  command('a',{'t':'jog-input','deck':0,'hand':0.,'scratch':True,'held':True});wait(lambda:all(j(n)['active'] for n in ('a','b')));before=j('b')['recoveries'];command('a',{'t':'disconnect'});wait(lambda:j('b')['recoveries']>before and settled('b'));evidence['departedSource']=report('b');launch('c','join',state('b')['room'],20000);wait(lambda:d('c')['ready'] and d('c')['nativePlaying'] and not j('c')['active']);time.sleep(.4);capture('successorLanding',.8,True,('b','c'))
  before=j('c')['landings'];command('c',{'t':'nudge','deck':0,'direction':-1,'down':True});time.sleep(.25);release('c',before,('b','c'));capture('successorControl',.7,True,('b','c'))
 (out/'events.json').write_text(json.dumps(evidence,indent=2))
 for proc in clients.values():assert proc.wait(timeout=48)==0
 recordings={}
 for n in clients:
  r=report(n)
  if a.source_software:
   assert r['sourceSoftware'] is True and r['audioDeviceOpened'] is False and r['engineSimulation'] is False
  assert r['status']=='CAPTURED' and not r['errors'] and r['mainsPeak']==0 and r['nativeAnchorDropped']==r['nativeServoDropped']==0,r
  raw=(out/(n+'.wav')).read_bytes();at=12;chunks={}
  while at+8<=len(raw):key,size=struct.unpack_from('<4sI',raw,at);chunks[key]=raw[at+8:at+8+size];at+=8+size+(size&1)
  values=array.array('f');values.frombytes(chunks[b'data']);assert values and all(math.isfinite(v) for v in values);rms=math.sqrt(sum(v*v for v in values)/len(values));assert rms>1e-4;assert r['recordingReport']['droppedFrames']==0;recordings[n]={'frames':len(values)//2,'rms':rms,'jog':r['jogRuntime'][0],'servo':r['servo'][0]}
  if n in paused_audio_frames:
   first,last=paused_audio_frames[n]
   assert 0<=first<last<=len(values)//2,(first,last)
   pcm=values[2*first:2*last]
   mean=sum(pcm)/len(pcm)
   ac_rms=math.sqrt(sum((v-mean)**2 for v in pcm)/len(pcm))
   assert ac_rms>1e-4,(n,ac_rms)
   recordings[n]['pausedScratch']={'frames':last-first,'acRms':ac_rms}
 steady_names=['baseline','positiveLanding','fineTapLanding','scratchLanding','pausedLanding'] if a.scenario=='basic' else ['baseline','contentionLanding','retouchLanding','futureLanding','loopLanding','coldLanding','handoffRelease','successorLanding','successorControl']
 if 'coldPausedLanding' in evidence:steady_names.append('coldPausedLanding')
 result={'status':'PASS','maximumSteadyNativeDifferenceMs':max(r['differenceMs'] for k in steady_names for r in evidence[k] if r['eligible']),'recordings':recordings,'scenario':a.scenario,'sourceSoftware':a.source_software,'scope':'Actual native booths, isolated same-PC relay, '+('source-engine software audio output' if a.source_software else 'muted device output'),'WANTested':False,'physicalListeningMIDI':False};(out/'result.json').write_text(json.dumps(result,indent=2));print(json.dumps(result,indent=2))
except Exception as e:
 (out/'events.json').write_text(json.dumps(evidence,indent=2));(out/'result.json').write_text(json.dumps({'status':'FAIL','error':str(e)},indent=2));raise
finally:
 for proc in clients.values():
  if proc.poll() is None:proc.kill();proc.wait(timeout=5)
 for n in clients:
  try:
   folder=pathlib.Path(report(n)['temporaryDirectory'])
   if folder.is_dir() and not folder.is_symlink() and folder.name.startswith('SyzygyNative-') and folder.resolve().parent==pathlib.Path(tempfile.gettempdir()).resolve():shutil.rmtree(folder)
  except (OSError,ValueError,KeyError):pass
 if service.poll() is None:
  service.stdin.close()
  try:service.wait(timeout=5)
  except subprocess.TimeoutExpired:service.kill();service.wait(timeout=5)
