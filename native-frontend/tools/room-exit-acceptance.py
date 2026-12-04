"""Exercise the desktop room exit workflow with native playback."""
import argparse,array,base64,hashlib,json,math,os,pathlib,shutil,struct,subprocess,tempfile,time,wave
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);p.add_argument('--replace-future-loop',action='store_true');p.add_argument("--source-software", action="store_true", help="Use the source engine with no audio device");a=p.parse_args();exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);root=pathlib.Path(__file__).resolve().parents[2]
source_options = {'sourceSoftware': True, 'sourceDirect': False} if a.source_software else {}
if a.source_software and exe.with_name('syzygy-engine-x64.exe').exists():
 raise ValueError('Use a source-only executable to verify source-engine room transitions')
source=out/'jog-track.wav';samples=array.array('h')
for i in range(24000*90):
 t=i/24000;v=int(16000*(.3*math.sin(2*math.pi*100*t)+.3*math.sin(2*math.pi*1000*t)+.3*math.sin(2*math.pi*6000*t)));samples.extend((v,int(v*.8)))
with wave.open(str(source),'wb') as f:f.setnchannels(2);f.setsampwidth(2);f.setframerate(24000);f.writeframes(samples.tobytes())
with source.open('rb') as f:source_hash=hashlib.file_digest(f,'sha256').hexdigest()
prepared={'prepared':True,'bpm':120.,'firstBeatSec':0.,'key':'6A','title':'Jog acceptance','variable':False,'beats':[],'threeBand':base64.b64encode(bytes([30,60,90])*100).decode(),'rgb':'','hotCues':[{'hotCue':1,'timeSec':2.,'comment':'Prepared cue','color':{'r':255,'g':40,'b':20}}]}
service=subprocess.Popen([str(exe.parent/'node.exe'),str(root/'native-frontend/tools/room-test-service.mjs')],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=(out/'service.log').open('w'),creationflags=subprocess.CREATE_NO_WINDOW);clients={};commands={};evidence={}
def report(n):
 end=time.monotonic()+2
 while True:
  try:return json.loads((out/(n+'.json')).read_text(encoding='utf-8'))
  except (OSError,json.JSONDecodeError):
   if time.monotonic()>end:raise
   time.sleep(.005)
def d(n):return report(n)['decks'][0]
def j(n):return report(n)['jogRuntime'][0]
def state(n):return report(n)['session']
def wait(test,seconds=10,label='room exit condition'):
 end=time.monotonic()+seconds
 while time.monotonic()<end:
  try:
   v=test()
   if v:return v
  except (OSError,json.JSONDecodeError,KeyError,TypeError):pass
  time.sleep(.025)
 raise AssertionError(f'Timed out waiting for {label}')
def command(n,c):
 commands[n].append({'id':len(commands[n])+1,'command':c});p=out/(n+'.commands.json');tmp=p.with_suffix('.tmp');tmp.write_text(json.dumps(commands[n]),encoding='utf-8');end=time.monotonic()+2
 while True:
  try:os.replace(tmp,p);return
  except PermissionError:
   if time.monotonic()>end:raise
   time.sleep(.01)
def launch(n,mode,code=None,duration=None):
 if duration is None:duration=60000
 config=out/(n+'.config.json');config.write_text(json.dumps({'service':url,'mode':mode,'code':code,'peer':n*4,'name':n,'durationMs':duration,'sharedTracks':True,**source_options}),encoding='utf-8');commands[n]=[];clients[n]=subprocess.Popen([str(exe),'--shared-mixer-probe',str(config),str(out/(n+'.json'))],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(n+'-profile'))},creationflags=subprocess.CREATE_NO_WINDOW);wait(lambda:report(n)['audioReady'] and report(n)['recording'] and state(n)['phase']=='joined')
def line(d,at):
 tr=d['transportAtNow'];return tr['pos']+(max(0,at-tr['at'])/1000*tr['rate'] if tr['playing'] else 0.)
def phase_error(report):
 ds=report['decks'];now=report['session']['sessionNow'];points=[]
 for d in ds[:2]:
  at=now+(d['rawHostNs']-report['nativeNowNs'])/1e6;points.append((d['rawPosition']+(now-at)/1000*d['rate']-d['gridOrigin'])*d['gridBpm']/60)
 return abs((points[0]-points[1]+.5)%1-.5)
def capture(label):evidence[label]={n:report(n) for n in clients}
def master(n,i):return report(n)['decks'][i]['tempoMaster']
def sync(n,i):return report(n)['decks'][i]['syncOn']
def midi(n,i,key,upper=False):command(n,dict(t='midi-button',target='d'+str(i)+'@cdj-3000x:'+key,upperBank=upper))
def sample(label):
 time.sleep(.45);rows=[]
 for _ in range(12):rows.append({n:phase_error(report(n)) for n in ('a','b')});time.sleep(.025)
 evidence[label]=dict(errors=rows,reports={n:report(n) for n in clients});assert max(max(v.values()) for v in rows)<.03,rows
try:
 url=json.loads(service.stdout.readline())['url'];launch('a','host',duration=28000);launch('b','join',state('a')['room'],duration=26000);wait(lambda:state('b')['clockSynced'] and state('a')['compatiblePeers']==1)
 for i,bpm in enumerate((120.,126.,120.,120.)):
  command('a',dict(t='load',deck=i,source=str(source),preparation={**prepared,'bpm':bpm}));wait(lambda:all(report(n)['decks'][i]['ready'] for n in clients));command('a',dict(t='seek',deck=i,position=5.+i*.13))
 for i in range(4):command('a',dict(t='ui-control',path='ch'+str(i)+'.fader',value=.5 if i<2 else 0.))
 command('a',dict(t='play',deck=0));wait(lambda:all(report(n)['decks'][0]['nativePlaying'] for n in clients));midi('b',1,'sync');wait(lambda:all(sync(n,1) for n in clients));command('a',dict(t='play',deck=1));wait(lambda:all(report(n)['decks'][1]['nativePlaying'] for n in clients));sample('beforeExit')
 command('b',dict(t='monitor',field='cue',deck=0,on=True))
 wait(lambda:report('b')['privateCue'][0] and not report('a')['privateCue'][0])
 command('b',dict(t='jog-input',deck=0,hand=0.,scratch=True,held=True))
 wait(lambda:report('b')['decks'][0]['nativeJogging'])
 command('b',dict(t='leave-room',expectRejected=True))
 wait(lambda:'Release the platter' in report('b')['message'])
 assert state('b')['phase']=='joined'
 capture('heldJogExitProtected')
 before_release=report('b')
 command('b',dict(t='jog-release',deck=0))
 def released():
  guest=report('b')
  if guest['decks'][0]['nativeJogging'] or guest['jogRuntime'][0]['settling']:
   return False
  if not a.source_software:
   return True
  anchor=guest['decks'][0]['nativeAnchor']
  return (anchor['correlated'] and anchor['trackId']==guest['decks'][0]['nativeTrackId']
          and guest['jogRuntime'][0]['landings']==before_release['jogRuntime'][0]['landings']+1
          and guest['nativeAnchorSamples']==before_release['nativeAnchorSamples']+1)
 wait(released)
 capture('renderJogLanding')
 command('b',dict(t='cue-button',deck=3,held=True));wait(lambda:report('b')['decks'][3]['cueHeld']);command('b',dict(t='leave-room',expectRejected=True));wait(lambda:'Release the platter' in report('b')['message']);assert state('b')['phase']=='joined';command('b',dict(t='cue-button',deck=3,held=False));wait(lambda:not report('b')['decks'][3]['cueHeld']);capture('heldCueExitProtected')
 command('a',dict(t='fx-control',path='fx.automatic',value=0.));command('a',dict(t='fx-control',path='fx.bpm',value=123.));wait(lambda:report('b')['fxControls']['fx.automatic']==0.)
 # Keep multiple native future stages and geometry while retiring only networking.
 now=state('a')['sessionNow'];loop=dict(active=True,hasLoop=True,start=4.,end=6.,beats=4.,pending=None)
 command('a',dict(t='loop-edit',deck=2,state=loop,placement=dict(pos=5.,rate=1.,playing=True),at=now));command('a',dict(t='loop-edit',deck=2,state={**loop,'end':8.,'beats':8.},at=now+2500))
 for delay,pos,playing in ((2500,7.,True),(3500,8.,True),(4500,9.,False)):command('a',dict(t='scheduled-transport',deck=3,pos=pos,rate=1.,playing=playing,at=now+delay))
 wait(lambda:len(report('b')['session']['deckFacts'])>10)
 command('a',dict(t='cue-edit',deck=0,slot=1,cue=dict(timeSec=3.,comment='Retain on exit',color=dict(r=30,g=200,b=100))))
 wait(lambda:report('b')['decks'][0]['cueBank'][1] is not None)
 # Prepare the Room panel before starting the short correction. Reopening it
 # after observing slide 1 can let slide 2 land before Leave is processed.
 command('b',dict(t='room-ui',action='show'))
 wait(lambda:report('b')['roomPanel'] is not None,label='the Room panel before the correction')
 command('b',dict(t='seek',deck=1,position=report('b')['decks'][1]['position']+.17))
 midi('b',1,'sync');wait(lambda:not sync('b',1));midi('b',1,'sync')
 def correction_started():
  guest=report('b')
  return guest if guest['decks'][1]['transportAtNow'].get('slide')==1 else None
 before=wait(correction_started,label='the start of the shared SYNC correction')
 leave_started=time.monotonic()
 command('b',dict(t='leave-room'))
 evidence['pendingBeforeExit']={'a':report('a'),'b':before}
 wait(lambda:state('b')['phase']=='offline' and not report('b')['sharedTracksEnabled'])
 assert report('b')['roomPanel']['connection']==report('b')['roomPanel']['toolbar']=='Offline Solo'
 capture('leftRoom')
 evidence['leaveTiming']={'elapsedMs':(time.monotonic()-leave_started)*1000,'messageLoop':report('b')['messageLoop']}
 if a.replace_future_loop:command('b',dict(t='loop-resize',deck=2,factor=.5));wait(lambda:report('b')['decks'][2]['loop']['end']==5.)
 phaseBefore=before['fxGrid'];phaseAfter=report('b')['fxGrid'];phaseExpected=phaseBefore['phase']+(phaseAfter['nativeAt']-phaseBefore['nativeAt'])*1e-9*phaseAfter['bps'];assert abs(phaseAfter['phase']-phaseExpected)<.02,(phaseBefore,phaseAfter,phaseExpected);assert all(report('b')['decks'][i]['ready'] for i in range(4));assert report('b')['privateCue']==before['privateCue'] and report('b')['master']==before['master'] and report('b')['phonesLevel']==before['phonesLevel'] and report('b')['phonesMix']==before['phonesMix'];assert report('b')['recording']
 wait(lambda:report('b')['decks'][1]['localTransport']['slide']==2,label='the imported SYNC correction tail after Leave')
 sample('correctionTailAfterExit')
 wait(lambda:report('b')['decks'][3]['nativePlaying'] and report('b')['decks'][3]['localTransport']['pos']==7.,seconds=5,label='the first imported transport position');capture('firstFutureTransport');wait(lambda:report('b')['decks'][3]['nativePlaying'] and report('b')['decks'][3]['localTransport']['pos']==8.,seconds=3,label='the second imported transport position');capture('secondFutureTransport');wait(lambda:not report('b')['decks'][3]['nativePlaying'] and abs(report('b')['decks'][3]['position']-9.)<.02,seconds=3,label='the imported transport stop');assert report('b')['decks'][2]['loop']['end']==(5. if a.replace_future_loop else 8.);
 if a.replace_future_loop:
  positions=[]
  for _ in range(12):positions.append(report('b')['decks'][2]['position']);time.sleep(.04)
  assert all(3.99<=v<5.01 for v in positions),positions
 capture('futureTransportAndLoopRetained')
 command('b',dict(t='rate',deck=0,value=1.1));wait(lambda:abs(report('b')['decks'][1]['rate']-132/126)<1e-8);time.sleep(.5);errors=[phase_error(report('b')) for _ in range(8)];assert max(errors)<.03,errors;assert abs(report('a')['decks'][0]['rate']-1)<1e-8;capture('soloTempoAfterExit')
 assert report('b')['decks'][0]['cueBank'][1]['comment']=='Retain on exit'
 if not a.source_software:
  command('b',dict(t='begin-capture'));time.sleep(.25);command('b',dict(t='finish-capture'));wait(lambda:report('b')['capturedAudio'] and report('b')['capturedAudio']['rms']>1e-4)
 capture('recordingAndProgrammeRetained')
 wait(lambda:not state('b')['networkWorkerRunning']);wait(lambda:state('a')['peers']==0)
 scratch={n:pathlib.Path(report(n)['temporaryDirectory']) for n in clients}
 guest_buffers=scratch['b']/'shared-transfers'
 wait(lambda:not any(guest_buffers.iterdir()) if guest_buffers.is_dir() else True)
 assert any(scratch['b'].glob('shared-audio*.wav')) and all(deck['ready'] for deck in report('b')['decks'])
 evidence['RoomTransferCleanup']={'helperStopped':True,'transferBundlesRemaining':0,'retainedDecks':4}
 for proc in clients.values():assert proc.wait(timeout=40)==0
 assert all(not folder.exists() for folder in scratch.values())
 with source.open('rb') as f:assert hashlib.file_digest(f,'sha256').hexdigest()==source_hash
 evidence['RoomTransferCleanup'].update(temporaryFoldersRemoved=True,sourceUnchanged=True)
 for n in clients:assert not report(n)['errors'] and report(n)['mainsPeak']==0,report(n)['errors']
 # Validate samples in the actual finished programme WAV, not only a tap.
 recorded={}
 for n in clients:
  r=report(n)
  if a.source_software:
   assert r['sourceSoftware'] is True and r['audioDeviceOpened'] is False and r['engineSimulation'] is False
  raw=(out/(n+'.wav')).read_bytes();at=12;audio=None
  while at+8<=len(raw):
   kind=raw[at:at+4];size=struct.unpack_from('<I',raw,at+4)[0]
   if kind==b'data':audio=raw[at+8:at+8+size];break
   at+=8+size+(size&1)
  assert audio and len(audio)%4==0
  values=array.array('f');values.frombytes(audio);assert all(math.isfinite(v) for v in values);mean=sum(values)/len(values);ac=math.sqrt(sum((v-mean)**2 for v in values)/len(values));assert ac>1e-5;
  recording=r['recordingReport'];assert recording['status']=='PASS' and recording['droppedFrames']==0 and recording['acceptedFrames']==recording['writtenFrames']==len(values)//2,recording
  recorded[n]=dict(frames=len(values)//2,acRms=ac)
  if n=='b' and a.source_software:
   # Continuous fixture tones straddle the observed leave interval.
   start=before['recordingReport']['acceptedFrames']-9600
   end=evidence['leftRoom']['b']['recordingReport']['acceptedFrames']+9600
   assert 0<=start<end<=len(values)//2,(start,end)
   block=2400
   rms=[math.sqrt(sum(v*v for v in values[2*i:2*(i+block)])/(2*block))
        for i in range(start,end-block+1,block)]
   assert rms and min(rms)>1e-4,rms
   recorded[n]['leaveWindow']={'firstFrame':start,'lastFrame':end,'minimum50msRms':min(rms)}
 result=dict(status='PASS',checks=list(evidence),maximumSoloBeatPhaseError=max(errors),sourceSoftware=a.source_software,recordedAudio=recorded,scope='Two actual native apps/engines and local relay; loaded playback, pending correction, three future transports and future loop geometry survive manual exit; private control values and programme recording retained; '+('source-engine software audio output' if a.source_software else 'muted native output')+'. No physical CUE/MIDI/listening or WAN acceptance.')
 (out/'result.json').write_text(json.dumps(result,indent=2));print(json.dumps(result,indent=2))
except Exception as e:
 (out/'result.json').write_text(json.dumps(dict(status='FAIL',error=str(e)),indent=2));raise
finally:
 (out/'events.json').write_text(json.dumps(evidence,indent=2))
 for proc in clients.values():
  if proc.poll() is None:
   try:proc.wait(timeout=40)
   except subprocess.TimeoutExpired:proc.kill();proc.wait(timeout=5)
 if service.poll() is None:service.stdin.close();service.wait(timeout=5)
