"""Actual native cue-bank editing/recovery; isolated relay and silent output gates.

Three real applications (two connected at a time), no WAN/hardware claim.
"""
import argparse,array,base64,hashlib,json,math,os,pathlib,shutil,struct,subprocess,tempfile,time,wave
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);p.add_argument('--source-software',action='store_true');a=p.parse_args()
exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);root=pathlib.Path(__file__).resolve().parents[2]
source=out/'prepared.wav';data=array.array('h')
for i in range(24000*24):
 t=i/24000;data.extend((int(3000*math.sin(2*math.pi*440*t)),int(3000*math.sin(2*math.pi*660*t))))
with wave.open(str(source),'wb') as f:f.setnchannels(2);f.setsampwidth(2);f.setframerate(24000);f.writeframes(data.tobytes())
prepared={'prepared':True,'bpm':120.,'firstBeatSec':.25,'key':'6A','title':'Shared cue acceptance','artist':'Fixture','variable':False,'beats':[],'threeBand':base64.b64encode(bytes([30,60,90])*100).decode(),'rgb':'','hotCues':[{'hotCue':1,'timeSec':1.25,'comment':'Intro','color':{'r':12,'g':34,'b':56}},{'hotCue':8,'timeSec':16.25,'comment':'Default color','color':{'r':0,'g':0,'b':0}}]}
service=subprocess.Popen([str(exe.parent/'node.exe'),str(root/'native-frontend/tools/room-test-service.mjs')],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=(out/'service.log').open('w'),creationflags=subprocess.CREATE_NO_WINDOW)
clients={};commands={};evidence={}
def report(n):
 end=time.monotonic()+2
 while True:
  try:return json.loads((out/(n+'.json')).read_text(encoding='utf-8'))
  except (FileNotFoundError,PermissionError,json.JSONDecodeError):
   if time.monotonic()>end:raise
   time.sleep(.005)
def state(n):return report(n)['session']
def deck(n,i=0):return report(n)['decks'][i]
def cue(n,slot=0,i=0):return deck(n,i)['cueBank'][slot]
def wait(predicate,seconds=12):
 until=time.monotonic()+seconds
 while time.monotonic()<until:
  try:
   v=predicate()
   if v:return v
  except (FileNotFoundError,PermissionError,json.JSONDecodeError):pass
  time.sleep(.025)
 raise AssertionError('Timed out waiting for native cue evidence')
def command(n,c):
 rows=commands[n];rows.append({'id':len(rows)+1,'command':c});target=out/(n+'.commands.json');tmp=target.with_suffix('.tmp');tmp.write_text(json.dumps(rows));until=time.monotonic()+2
 while True:
  try:os.replace(tmp,target);return
  except PermissionError:
   if time.monotonic()>until:raise
   time.sleep(.025)
def launch(n,mode,code=None):
 config=out/(n+'.config.json');config.write_text(json.dumps({'service':url,'mode':mode,'code':code,'peer':n*4,'name':n,'sourceSoftware':a.source_software,'sharedTracks':True,'durationMs':55000 if n!='c' else 20000,**({'seedSolo':{'deck':2,'source':str(source),'preparation':prepared,'cuePoint':9.25}} if n=='a' else {})}));commands[n]=[]
 clients[n]=subprocess.Popen([str(exe),'--shared-mixer-probe',str(config),str(out/(n+'.json'))],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(n+'-profile'))},creationflags=subprocess.CREATE_NO_WINDOW)
 def ready():
  snapshot=report(n)
  if snapshot['status']=='FAIL':raise AssertionError(snapshot)
  return snapshot['audioReady'] and snapshot['recording'] and snapshot['session']['phase']=='joined'
 wait(ready)
def payload(pos,label='Edited',loop=None):
 c={'timeSec':pos,'comment':label,'color':{'r':210,'g':65,'b':170}}
 if loop is not None:c['loopTimeSec']=loop
 return c
def both_cue(pos,slot=0):return all(cue(n,slot) is not None and abs(cue(n,slot)['timeSec']-pos)<1e-6 for n in ('a','b'))
def facts(n):return state(n)['cueFacts']
def both_point(pos):return all(abs(deck(n)['mainCuePoint']-pos)<1e-6 for n in ('a','b'))
def difference(a,b):
 x,y=deck(a),deck(b);at=max(x['sessionAtPosition'],y['sessionAtPosition']);return (x['position']+(at-x['sessionAtPosition'])*x['rate']/1000-y['position']-(at-y['sessionAtPosition'])*y['rate']/1000)*1000
try:
 guest_slot=out/'b-profile'/'SyzygyNativePreview'/'solo-cues-v1'/hashlib.sha256(source.read_bytes()).hexdigest()/'1.json'
 guest_slot.parent.mkdir(parents=True)
 guest_record=json.dumps({'cue':payload(19,'Private guest cue')}).encode()
 guest_slot.write_bytes(guest_record)
 url=json.loads(service.stdout.readline())['url'];launch('a','host');code=state('a')['room'];launch('b','join',code);wait(lambda:state('b')['clockSynced'] and state('a')['compatiblePeers']==1)
 wait(lambda:all(deck(n,2)['ready'] and deck(n,2)['mainCuePoint']==9.25 for n in ('a','b')));evidence['soloCueSeed']={n:deck(n,2) for n in ('a','b')}
 command('a',{'t':'load','deck':0,'source':str(source),'preparation':prepared});wait(lambda:all(deck(n)['ready'] for n in ('a','b')) and both_cue(1.25))
 assert all(cue(n,7)['color']=={'r':78,'g':139,'b':120} for n in ('a','b')), 'Prepared zero-color cue lost its legacy slot default'
 # Main programme CUE is shared; private headphone CUE remains unrelated.
 assert both_point(.25) and all(deck(n,2)['mainCuePoint']==9.25 for n in ('a','b'))
 command('a',{'t':'seek','deck':0,'position':2.75});wait(lambda:abs(deck('a')['position']-2.75)<.005)
 command('a',{'t':'cue-button','deck':0,'held':True,'shift':True});wait(lambda:both_point(2.75));command('a',{'t':'cue-button','deck':0,'held':False});wait(lambda:not deck('a')['cueHeld'])
 command('b',{'t':'seek','deck':0,'position':4.75});wait(lambda:abs(deck('b')['position']-4.75)<.005)
 command('b',{'t':'cue-button','deck':0,'held':True,'shift':True});wait(lambda:both_point(4.75));command('b',{'t':'cue-button','deck':0,'held':False})
 command('b',{'t':'cue-button','deck':0,'held':True});wait(lambda:all(deck(n)['nativePlaying'] for n in ('a','b')));time.sleep(.2);command('b',{'t':'cue-button','deck':0,'held':False});wait(lambda:all(not deck(n)['nativePlaying'] and abs(deck(n)['position']-4.75)<.005 for n in ('a','b')))
 command('a',{'t':'play','deck':0});wait(lambda:all(deck(n)['nativePlaying'] for n in ('a','b')));command('a',{'t':'cue-button','deck':0,'held':True});wait(lambda:all(not deck(n)['nativePlaying'] and abs(deck(n)['position']-4.75)<.005 for n in ('a','b')));command('a',{'t':'cue-button','deck':0,'held':False})
 command('a',{'t':'seek','deck':0,'position':5.25});wait(lambda:abs(deck('a')['position']-5.25)<.005);command('a',{'t':'manual-in','deck':0});wait(lambda:both_point(5.25))
 at=state('a')['sessionNow']+100
 command('a',{'t':'cue-edit','deck':0,'slot':-1,'cue':{'timeSec':6.25},'at':at});command('b',{'t':'cue-edit','deck':0,'slot':-1,'cue':{'timeSec':7.25},'at':at});wait(lambda:both_point(7.25));assert both_cue(1.25)
 old_point=next(f for f in facts('b') if f['slot']==-1 and f['peer']=='bbbb')
 command('a',{'t':'play','deck':0});wait(lambda:all(deck(n)['nativePlaying'] for n in ('a','b')));before=state('a')['deckFacts'];positions={n:deck(n)['position'] for n in ('a','b')}
 command('b',{'t':'cue-edit','deck':0,'slot':-1,'cue':{'timeSec':8.75}});wait(lambda:both_point(8.75));time.sleep(.25);assert state('a')['deckFacts']==before and all(deck(n)['position']>positions[n]+.15 for n in ('a','b'))
 command('a',{'t':'play','deck':0});wait(lambda:all(not deck(n)['nativePlaying'] for n in ('a','b')));evidence['mainCueSharedControls']={n:deck(n) for n in ('a','b')}
 command('a',{'t':'seek','deck':0,'position':3.25});wait(lambda:abs(deck('a')['position']-3.25)<.005);command('a',{'t':'hot','deck':0,'slot':1});wait(lambda:both_cue(3.25,1));evidence['createdThroughGuiHandler']={n:deck(n) for n in ('a','b')}
 command('b',{'t':'seek','deck':0,'position':5.75});wait(lambda:abs(deck('b')['position']-5.75)<.005);command('b',{'t':'hot','deck':0,'slot':0,'replace':True});wait(lambda:both_cue(5.75))
 # Full metadata and hot-loop end are shared independently of transport.
 command('a',{'t':'cue-edit','deck':0,'slot':2,'cue':payload(6.25,'Loop marker',8.25)});wait(lambda:all(cue(n,2)==payload(6.25,'Loop marker',8.25) for n in ('a','b')))
 at=state('a')['sessionNow']+100
 command('a',{'t':'cue-edit','deck':0,'slot':0,'cue':payload(7.25,'A simultaneous'),'at':at});command('b',{'t':'cue-edit','deck':0,'slot':0,'cue':payload(8.25,'B simultaneous'),'at':at});wait(lambda:both_cue(8.25));evidence['simultaneousWinner']={n:cue(n) for n in ('a','b')}
 old_b=next(f for f in facts('b') if f['peer']=='bbbb' and f['slot']==0)
 at=state('a')['sessionNow']+100
 command('a',{'t':'cue-edit','deck':0,'slot':0,'cue':payload(9.25),'at':at});command('b',{'t':'cue-edit','deck':0,'slot':0,'cue':None,'at':at});wait(lambda:cue('a') is None and cue('b') is None)
 tombstone=next(f for f in facts('b') if f['peer']=='bbbb' and f['slot']==0);command('b',{'t':'cue-replay','fact':old_b});command('b',{'t':'cue-replay','fact':tombstone});time.sleep(2.8);assert cue('a') is None and cue('b') is None;evidence['deletionAfterReplay']={n:facts(n) for n in ('a','b')}
 # Trigger first, immediately edit the slot again: transport keeps its resolved
 # target even though the metadata now points somewhere else.
 command('a',{'t':'seek','deck':0,'position':4.25});wait(lambda:abs(deck('a')['position']-4.25)<.005);command('a',{'t':'hot','deck':0,'slot':0});wait(lambda:both_cue(4.25))
 command('b',{'t':'hot','deck':0,'slot':0});command('b',{'t':'cue-edit','deck':0,'slot':0,'cue':payload(10.25,'After trigger')});wait(lambda:both_cue(10.25) and all(deck(n)['nativePlaying'] for n in ('a','b')));time.sleep(.4)
 transports=[f for f in state('b')['deckFacts'] if f['t']=='deck-transport' and f['deck']==0 and f['peer']=='bbbb'];assert any(f['pos']==4.25 and f['playing'] for f in transports),transports
 alignment=abs(difference('a','b'));assert alignment<25,alignment;evidence['resolvedTrigger']={'differenceMs':alignment,'transports':transports,'banks':{n:cue(n) for n in ('a','b')}}
 command('a',{'t':'play','deck':0});wait(lambda:all(not deck(n)['nativePlaying'] for n in ('a','b')))
 # Another personal copy of the active audio must retain the edited bank.
 command('b',{'t':'load','deck':0,'source':str(source),'preparation':{**prepared,'hotCues':[]}});time.sleep(.3);assert both_cue(10.25)
 command('b',{'t':'hot','deck':0,'slot':2,'erase':True});wait(lambda:cue('a',2) is None and cue('b',2) is None)
 command('a',{'t':'load','deck':1,'source':str(source),'preparation':prepared});wait(lambda:all(deck(n,1)['ready'] and cue(n,0,1)['timeSec']==1.25 and deck(n,1)['mainCuePoint']==.25 for n in ('a','b')));assert both_cue(10.25)
 changed=out/'replacement.wav';audio=bytearray(source.read_bytes());audio[-1]^=1;changed.write_bytes(audio);replacement=hashlib.sha256(audio).hexdigest()
 # Cancel a held programme CUE when its deck is replaced. An old release
 # must not issue a new transport against the replacement track.
 command('a',{'t':'cue-button','deck':0,'held':True});wait(lambda:all(deck(n)['nativePlaying'] for n in ('a','b')))
 command('b',{'t':'play','deck':0});wait(lambda:all(not deck(n)['nativePlaying'] for n in ('a','b')))
 assert not deck('a')['cueHeld'], "A peer's stop left the outgoing CUE hold active"
 command('a',{'t':'load','deck':0,'source':str(changed),'preparation':{**prepared,'hotCues':[{'hotCue':1,**payload(2.25,'Replacement')}]}});wait(lambda:all(deck(n)['ready'] and deck(n)['identity']==replacement for n in ('a','b')) and both_cue(2.25));assert cue('a',1) is None and cue('b',2) is None and cue('a',7) is None and cue('b',7) is None
 assert both_point(.25)
 before_release=state('a')['deckFacts'];command('a',{'t':'cue-button','deck':0,'held':False});time.sleep(.2);assert state('a')['deckFacts']==before_release
 command('b',{'t':'cue-replay','fact':old_point});time.sleep(.2);assert both_point(.25)
 command('b',{'t':'cue-edit','deck':0,'slot':-1,'cue':{'timeSec':12.75}});wait(lambda:both_point(12.75))
 command('b',{'t':'cue-replay','fact':old_b});time.sleep(.2);assert both_cue(2.25);command('b',{'t':'cue-edit','deck':0,'slot':0,'cue':payload(12.25,'Recovered winner')});wait(lambda:both_cue(12.25))
 command('b',{'t':'hot','deck':0,'slot':1,'erase':True});wait(lambda:any(f['slot']==1 and f['cue'] is None for f in facts('a')))
 command('b',{'t':'reconnect'});wait(lambda:state('b')['phase']=='reconnecting');wait(lambda:state('b')['phase']=='joined' and state('b')['compatiblePeers']==1 and both_cue(12.25) and both_point(12.75));evidence['reconnected']={n:deck(n) for n in ('a','b')}
 command('a',{'t':'handoff','peer':'bbbb'});wait(lambda:all(state(n)['authority']=='bbbb' for n in ('a','b')));command('a',{'t':'disconnect'});wait(lambda:state('b')['peers']==0);launch('c','join',code)
 wait(lambda:state('c')['clockSynced'] and deck('c')['ready'] and deck('c')['identity']==replacement and cue('c')==payload(12.25,'Recovered winner') and deck('c')['mainCuePoint']==12.75);assert cue('c',1) is None and any(f['slot']==1 and f['cue'] is None for f in facts('c'));wait(lambda:deck('c',2)['ready'] and deck('c',2)['mainCuePoint']==9.25);evidence['successorSnapshot']={n:deck(n) for n in ('b','c')}
 command('c',{'t':'cue-button','deck':0,'held':True});wait(lambda:deck('b')['nativePlaying'] and deck('c')['nativePlaying']);command('c',{'t':'cue-button','deck':0,'held':False});wait(lambda:all(not deck(n)['nativePlaying'] and abs(deck(n)['position']-12.75)<.005 for n in ('b','c')))
 command('c',{'t':'hot','deck':0,'slot':0});wait(lambda:deck('b')['nativePlaying'] and deck('c')['nativePlaying']);time.sleep(.4);successor_alignment=abs(difference('b','c'));assert successor_alignment<25,successor_alignment
 evidence['successorTriggerDifferenceMs']=successor_alignment;(out/'events.json').write_text(json.dumps(evidence,indent=2))
 for n,proc in clients.items():assert proc.wait(timeout=58)==0
 recordings={}
 for n in clients:
  r=report(n);assert r['status']=='CAPTURED' and not r['errors'] and r['mainsPeak']==0 and r['nativeServoDropped']==0,r
  if a.source_software:assert r['sourceSoftware'] and not r['audioDeviceOpened'] and not r['engineSimulation']
  raw=(out/(n+'.wav')).read_bytes();at=12;chunks={}
  while at+8<=len(raw):key,size=struct.unpack_from('<4sI',raw,at);chunks[key]=raw[at+8:at+8+size];at+=8+size+(size&1)
  samples=array.array('f');samples.frombytes(chunks[b'data']);assert samples and all(math.isfinite(v) for v in samples);rms=math.sqrt(sum(v*v for v in samples)/len(samples));assert rms>1e-4
  assert r['recordingReport']['droppedFrames']==0 and r['recordingReport']['acceptedFrames']==r['recordingReport']['writtenFrames']==len(samples)//2;recordings[n]={'frames':len(samples)//2,'rms':rms}
 result={'status':'PASS','checks':['GUI create/replace/delete shared immediately','offline Solo cue survives room hosting and shared asset reuse','shared Shift-CUE point, momentary audition and playing CUE stop','simultaneous main cue edits independent of hot slots','main cue edit leaves playing transport unchanged','held cue release cannot affect a replacement track','main cue stale/reconnect/succession recovery','labels/colors/loop metadata','prepared zero-color slot default and slot H generation isolation','simultaneous same-slot editing','delete versus replacement','stale and duplicated retransmissions','resolved trigger survives later metadata edit','same-audio personal bank protection','deck/load generation isolation','snapshot/reconnect','host succession after original uploader departure','new native peer transfers audio and restores edited bank/tombstone','successor shared trigger','three nonzero programme recordings'],'recordings':recordings,'nativeTriggerDifferenceMs':alignment,'successorTriggerDifferenceMs':successor_alignment,'scope':'Three actual native apps on one Windows PC, isolated authenticated application relay, hold=0/mainOut=0','WANTested':False,'physicalListeningTested':False}
 assert guest_slot.read_bytes()==guest_record and sorted(guest_slot.parent.parent.rglob('*.json'))==[guest_slot]
 for n in ('a','c'):assert not (out/(n+'-profile')/'SyzygyNativePreview'/'solo-cues-v1').exists()
 result['checks'].append('Guest personal cue file stays isolated from the shared bank and remains byte-identical')
 if a.source_software:result['scope']='Three source-only native apps on one Windows PC, isolated authenticated relay, software audio output'
 (out/'result.json').write_text(json.dumps(result,indent=2));print(json.dumps(result,indent=2))
except Exception as e:
 (out/'result.json').write_text(json.dumps({'status':'FAIL','error':str(e)},indent=2));(out/'events.json').write_text(json.dumps(evidence,indent=2));raise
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
