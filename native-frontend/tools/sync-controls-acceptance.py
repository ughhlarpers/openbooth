"""Shared SYNC and master buttons on native source audio with simulated MIDI input."""
import argparse,array,base64,json,math,os,pathlib,shutil,struct,subprocess,tempfile,time,wave
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);a=p.parse_args();exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);root=pathlib.Path(__file__).resolve().parents[2]
source=out/'jog-track.wav';samples=array.array('h')
for i in range(24000*90):
 t=i/24000;v=int(16000*(.3*math.sin(2*math.pi*100*t)+.3*math.sin(2*math.pi*1000*t)+.3*math.sin(2*math.pi*6000*t)));samples.extend((v,int(v*.8)))
with wave.open(str(source),'wb') as f:f.setnchannels(2);f.setsampwidth(2);f.setframerate(24000);f.writeframes(samples.tobytes())
prepared={'prepared':True,'bpm':120.,'firstBeatSec':0.,'key':'6A','title':'Jog acceptance','variable':False,'beats':[],'threeBand':base64.b64encode(bytes([30,60,90])*100).decode(),'rgb':'','hotCues':[{'hotCue':1,'timeSec':2.,'comment':'Prepared cue','color':{'r':255,'g':40,'b':20}}]}
service=subprocess.Popen([str(exe.parent/'node.exe'),str(root/'native-frontend/tools/room-test-service.mjs')],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=(out/'service.log').open('w'),creationflags=subprocess.CREATE_NO_WINDOW);clients={};commands={};evidence={}
def report(n):
 end=time.monotonic()+2
 while True:
  try:return json.loads((out/(n+'.json')).read_text(encoding='utf-8'))
  except (OSError,json.JSONDecodeError):
   if time.monotonic()>end:raise
   time.sleep(.005)
def state(n):return report(n)['session']
def wait(test,seconds=10):
 end=time.monotonic()+seconds
 while time.monotonic()<end:
  try:
   v=test()
   if v:return v
  except (OSError,json.JSONDecodeError,KeyError,TypeError):pass
  time.sleep(.025)
 raise AssertionError(f'Shared SYNC timeout: {test.__code__.co_filename}:{test.__code__.co_firstlineno}')
def command(n,c):
 commands[n].append({'id':len(commands[n])+1,'command':c});p=out/(n+'.commands.json');tmp=p.with_suffix('.tmp');tmp.write_text(json.dumps(commands[n]),encoding='utf-8');end=time.monotonic()+2
 while True:
  try:os.replace(tmp,p);return
  except PermissionError:
   if time.monotonic()>end:raise
   time.sleep(.01)
def launch(n,mode,code=None):
 config=out/(n+'.config.json');config.write_text(json.dumps({'service':url,'mode':mode,'code':code,'peer':n*4,'name':n,'durationMs':60000,'sharedTracks':True,'sourceSoftware':True}),encoding='utf-8');commands[n]=[];clients[n]=subprocess.Popen([str(exe),'--shared-mixer-probe',str(config),str(out/(n+'.json'))],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(n+'-profile'))},creationflags=subprocess.CREATE_NO_WINDOW);wait(lambda:report(n)['audioReady'] and report(n)['recording'] and state(n)['phase']=='joined')
def line(d,at):
 tr=d['transportAtNow'];return tr['pos']+(max(0,at-tr['at'])/1000*tr['rate'] if tr['playing'] else 0.)
def phase_error(snapshot):
 assert snapshot['nativeServoSamples'] > 0
 phases = []
 for deck in snapshot['decks'][:2]:
  assert deck['nativePlaying'] and deck['nativeTrackId'] > 0 and deck['gridBpm'] > 0
  age_ms = (snapshot['nativeNowNs'] - deck['rawHostNs']) / 1e6
  assert -25 < age_ms < 100, (deck['nativeTrackId'], age_ms)
  position = deck['rawPosition'] + age_ms / 1000 * deck['rate']
  phases.append((position - deck['gridOrigin']) * deck['gridBpm'] / 60)
 return abs((phases[0] - phases[1] + .5) % 1 - .5)
def capture(label):evidence[label]={n:report(n) for n in clients}
def master(n,i):return report(n)['decks'][i]['tempoMaster']
def sync(n,i):return report(n)['decks'][i]['syncOn']
def midi(n,i,key,upper=False):command(n,dict(t='midi-button',target='d'+str(i)+'@cdj-3000x:'+key,upperBank=upper))
def sample(label):
 time.sleep(.45);rows=[]
 last={n:report(n)['nativeNowNs'] for n in ('a','b')}
 def fresh_reports():
  current={n:report(n) for n in last}
  return current if all(r['nativeNowNs']>last[n] for n,r in current.items()) else None
 for _ in range(8):
  current=wait(fresh_reports,3)
  rows.append({n:phase_error(r) for n,r in current.items()})
  last={n:r['nativeNowNs'] for n,r in current.items()}
 evidence[label]=dict(errors=rows,reports=current)
 assert max(max(v.values()) for v in rows)<.03,rows
try:
 url=json.loads(service.stdout.readline())['url'];launch('a','host');launch('b','join',state('a')['room']);wait(lambda:state('b')['clockSynced'] and state('a')['compatiblePeers']==1)
 for i,bpm in enumerate((120.,126.,120.,128.)):
  command('a',dict(t='load',deck=i,source=str(source),preparation={**prepared,'bpm':bpm}));wait(lambda:all(report(n)['decks'][i]['ready'] for n in clients));command('a',dict(t='seek',deck=i,position=5.+i*.13))
 for i in range(4):command('a',dict(t='ui-control',path='ch'+str(i)+'.fader',value=.55 if i<2 else 0.))
 command('a',dict(t='play',deck=0));wait(lambda:all(report(n)['decks'][0]['nativePlaying'] and master(n,0) for n in clients));capture('firstPlayingMaster')
 midi('a',0,'sync',True);wait(lambda:all(sync(n,2) and not sync(n,0) for n in clients));midi('b',1,'sync',True);wait(lambda:all(sync(n,3) for n in clients));midi('b',1,'sync');wait(lambda:all(sync(n,1) and abs(report(n)['decks'][1]['rate']-120/126)<1e-8 for n in clients))
 assert all(not d['playing'] and not d['nativePlaying']
            for n in clients for d in report(n)['decks'][1:])
 capture('sharedBankedSyncMidi')
 command('b',dict(t='play',deck=1));wait(lambda:all(report(n)['decks'][1]['nativePlaying'] for n in clients));sample('alignedSharedStart')
 # The shared policy can choose a negative nearest aligned position at cue zero.
 command('a',dict(t='play',deck=1));wait(lambda:all(not report(n)['decks'][1]['playing'] for n in clients));command('a',dict(t='seek',deck=1,position=0.));wait(lambda:all(abs(report(n)['decks'][1]['uiPosition'])<.001 for n in clients))
 for c in (dict(t='seek',deck=0,position=5.375),dict(t='play',deck=1)):commands['a'].append({'id':len(commands['a'])+1,'command':c})
 p=out/'a.commands.json';tmp=p.with_suffix('.tmp');tmp.write_text(json.dumps(commands['a']));os.replace(tmp,p)
 wait(lambda:all(report(n)['decks'][1]['nativePlaying'] for n in clients));sample('zeroCueAlignedStart');assert all(report(n)['decks'][1]['transportAtNow']['pos']==0 for n in clients),'Boundary adapter not exercised'
 midi('b',1,'master');wait(lambda:all(master(n,1) and not master(n,0) for n in clients));midi('a',0,'master');wait(lambda:all(master(n,0) and not master(n,1) for n in clients));capture('bothDJsSelectMaster')
 offPhase=report('b');command('b',dict(t='seek',deck=1,position=line(offPhase['decks'][1],offPhase['session']['sessionNow'])+.30));time.sleep(.2);midi('b',1,'sync');wait(lambda:all(not sync(n,1) for n in clients));midi('b',1,'sync');wait(lambda:all(sync(n,1) and report(n)['decks'][1]['transportAtNow'].get('slide')==1 and abs(report(n)['decks'][1]['rate']-report(n)['decks'][1]['nominalRate'])>.001 and abs(report(n)['decks'][1]['nominalRate']-120/126)<1e-8 for n in clients))
 for n in clients:
  d=report(n)['decks'][1];assert abs(d['nominalRate']-120/126)<1e-8 and abs(d['pitchValue']-120/126)<.0000051 and abs(d['rate']-d['nominalRate'])>.001
 capture('nominalPitchDuringCorrection')
 command('a',dict(t='rate',deck=0,value=1.1));wait(lambda:all(abs(report(n)['decks'][1]['rate']-132/126)<1e-8 and report(n)['decks'][1]['transportAtNow'].get('slide')==2 for n in clients));sample('pendingFollowViaUI')
 # A loop that ends at the file boundary must keep the master running.
 loop_at_end = dict(active=True,hasLoop=True,start=88.5,end=90.,beats=3.,pending=None)
 def place_tail_loop(active, position):
  command('a',dict(t='loop-edit',deck=0,state={**loop_at_end,'active':active},
                   placement=dict(pos=position,rate=1.1,playing=True,
                                  launch=False,seamless=False,ramp=False)))
 place_tail_loop(True,89.25)
 wait(lambda:all(report(n)['decks'][0]['loopAtNow'].get('active') and
                 report(n)['decks'][0]['nativePlaying'] for n in clients))
 loop_started=state('a')['sessionNow']
 wait(lambda:state('a')['sessionNow']>loop_started+1800)
 for n in clients:
  d=report(n)['decks'][0]
  assert d['nativePlaying'] and d['playing'] and d['tempoMaster'] and 88.45<=d['position']<=90.,d
 capture('loopAtEndKeepsPlaying')

 eof_frames={n:[report(n)['recordingReport']['acceptedFrames']] for n in clients}
 place_tail_loop(False,89.45)
 wait(lambda:all(not report(n)['decks'][0]['loopAtNow'].get('active') for n in clients))
 def ended_with_handover():
  for n in clients:
   snapshot=report(n)
   ended, continuing=snapshot['decks'][:2]
   stop=ended['transportAtNow']
   if (ended['playing'] or ended['nativePlaying'] or ended['tempoMaster']
       or stop['playing'] or abs(stop['pos']-90.)>=.001
       or not continuing['nativePlaying'] or not continuing['tempoMaster']):
    return False
  return True
 wait(ended_with_handover,5)
 capture('naturalEndHandsOverMaster')
 for n in clients:
  wait(lambda:report(n)['recordingReport']['acceptedFrames']>=eof_frames[n][0]+48000)
  eof_frames[n].append(report(n)['recordingReport']['acceptedFrames'])
 command('a',dict(t='seek',deck=0,position=5.))
 wait(lambda:all(abs(report(n)['decks'][0]['position']-5.)<.001 for n in clients))
 command('a',dict(t='play',deck=0))
 wait(lambda:all(report(n)['decks'][0]['nativePlaying'] and
                 report(n)['decks'][0]['position']>5.05 and master(n,1) for n in clients))
 capture('explicitReplayAfterNaturalEnd')
 # A hot cue is also a shared play intent and must select a usable master.
 command('b',dict(t='play',deck=1));wait(lambda:all(not report(n)['decks'][1]['playing'] for n in clients));command('a',dict(t='play',deck=0));wait(lambda:all(not report(n)['decks'][0]['playing'] for n in clients));command('a',dict(t='ui-control',path='ch2.fader',value=.55));command('a',dict(t='hot',deck=2,slot=0));wait(lambda:all(report(n)['decks'][2]['nativePlaying'] and master(n,2) for n in clients));capture('hotCueSelectsMaster')
 command('b',dict(t='reconnect'));wait(lambda:state('b')['phase']=='reconnecting');wait(lambda:state('b')['phase']=='joined' and state('b')['clockSynced'] and master('b',2) and all(sync('b',i) for i in (1,2,3)));capture('reconnectControls')
 command('a',dict(t='handoff',peer='bbbb'));wait(lambda:state('b')['authority']=='bbbb');command('a',dict(t='disconnect'));wait(lambda:state('b')['peers']==0);launch('c','join',state('b')['room']);wait(lambda:state('c')['clockSynced'] and all(report('c')['decks'][i]['ready'] for i in range(4)) and report('c')['decks'][2]['nativePlaying'] and master('c',2) and all(sync('c',i) for i in (1,2,3)));capture('successorNewPeerControls')
 # Capture audio after the successor loads the active deck.
 for n in ('b','c'):
  initial=report(n)['recordingReport']['acceptedFrames']
  wait(lambda:report(n)['recordingReport']['acceptedFrames']>=initial+24000)
 for n in clients:command(n,dict(t='finish-probe'))
 recordings={}
 for n,proc in clients.items():
  assert proc.wait(timeout=20)==0,(n,proc.returncode)
  r=report(n)
  assert r['status']=='CAPTURED' and r['commandId']==len(commands[n])
  assert r['sourceSoftware'] and not r['engineSimulation'] and not r['audioDeviceOpened']
  assert not r['errors'] and r['mainsPeak']==0 and r['nativeServoDropped']==r['nativeAnchorDropped']==0,r['errors']
  raw=(out/(n+'.wav')).read_bytes()
  assert raw[:4]==b'RIFF' and raw[8:12]==b'WAVE'
  offset=12;chunks={}
  while offset+8<=len(raw):
   key,size=struct.unpack_from('<4sI',raw,offset)
   chunks[key]=raw[offset+8:offset+8+size]
   assert len(chunks[key])==size
   offset+=8+size+(size&1)
  fmt,channels,rate,_,_,bits=struct.unpack_from('<HHIIHH',chunks[b'fmt '])
  assert fmt in (3,65534) and channels==2 and rate==48000 and bits==32
  samples=array.array('f',chunks[b'data'])
  assert samples and len(samples)%channels==0 and all(math.isfinite(v) for v in samples)
  frames=len(samples)//channels;rr=r['recordingReport']
  assert rr['status']=='PASS' and rr['acceptedFrames']==rr['writtenFrames']==frames and rr['droppedFrames']==0,rr
  assert rr['takeIncomplete'] is False and rr['lossCountKnown'] is True,rr
  rms=math.sqrt(sum(x*x for x in samples)/len(samples))
  assert rms>1e-4,(n,rms)
  if n in eof_frames:
   start,end=eof_frames[n]
   assert 0<start<end<=frames and end-start>=48000
   block_peaks=[max(map(abs,samples[at:at+960])) for at in range(start*2,end*2-959,960)]
   assert min(block_peaks)>.001,(n,min(block_peaks))
  recordings[n]={'frames':frames,'rms':rms,'droppedFrames':rr['droppedFrames']}
  if n in eof_frames:
   recordings[n]['eofWindow']={'startFrame':start,'endFrame':end,
                               'blocks':len(block_peaks),'minimumPeak':min(block_peaks)}
 phase_samples = [
  row for label in ('alignedSharedStart', 'zeroCueAlignedStart', 'pendingFollowViaUI')
  for row in evidence[label]['errors']
 ]
 result = dict(
  status='PASS',
  scope='Three native source-engine clients over an isolated Windows relay, with simulated MIDI and software audio output.',
  checks=list(evidence),
  maximumSettledNativeBeatPhaseError=max(max(row.values()) for row in phase_samples),
  phaseSamplesPerBooth=len(phase_samples),
  recordings=recordings,
  WANTested=False,
  physicalMIDITested=False,
  physicalListeningTested=False,
 )
 (out/'result.json').write_text(json.dumps(result,indent=2));print(json.dumps(result,indent=2))
except Exception as e:
 (out/'result.json').write_text(json.dumps(dict(status='FAIL',error=str(e)),indent=2));raise
finally:
 (out/'events.json').write_text(json.dumps(evidence,indent=2))
 for proc in clients.values():
  if proc.poll() is None:
   try:proc.wait(timeout=70)
   except subprocess.TimeoutExpired:proc.kill();proc.wait(timeout=5)
 for n in clients:
  try:
   folder=pathlib.Path(report(n)['temporaryDirectory'])
   if folder.is_dir() and not folder.is_symlink() and folder.name.startswith('SyzygyNative-') and folder.resolve().parent==pathlib.Path(tempfile.gettempdir()).resolve():shutil.rmtree(folder)
  except (OSError,ValueError,KeyError):pass
 if service is not None and service.poll() is None:service.stdin.close();service.wait(timeout=5)
