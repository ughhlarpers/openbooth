"""Preserved servo on real native render-frame feedback and isolated peers.

Fault commands affect owned native engines only; output gates remain silent.
"""
import argparse,array,base64,json,math,os,pathlib,shutil,struct,subprocess,tempfile,time,wave
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);a=p.parse_args();exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);root=pathlib.Path(__file__).resolve().parents[2]
source=out/'servo-fixture.wav';cycle=b''.join(struct.pack('<hh',int(3000*math.sin(i*2*math.pi/100)),int(3000*math.sin(i*2*math.pi/80))) for i in range(400))
with wave.open(str(source),'wb') as f:f.setparams((2,2,24000,0,'NONE','not compressed'));f.writeframes(cycle*4200)
prepared={'prepared':True,'bpm':120.,'firstBeatSec':0.,'key':'6A','title':'Servo fixture','artist':'Acceptance','variable':False,'beats':[],'hotCues':[],'threeBand':base64.b64encode(bytes([20,40,60])*100).decode(),'rgb':''}
service=subprocess.Popen([str(exe.parent/'node.exe'),str(root/'native-frontend/tools/room-test-service.mjs')],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=(out/'service.log').open('w'),creationflags=subprocess.CREATE_NO_WINDOW)
clients={};commands={};evidence={}
def report(n):
 until=time.monotonic()+2
 while True:
  try:return json.loads((out/(n+'.json')).read_text(encoding='utf-8'))
  except (FileNotFoundError,PermissionError,json.JSONDecodeError):
   if time.monotonic()>until:raise
   time.sleep(.005)
def state(n):return report(n)['session']
def deck(n):return report(n)['decks'][0]
def servo(n):return report(n)['servo'][0]
def wait(predicate,seconds=10):
 until=time.monotonic()+seconds
 while time.monotonic()<until:
  try:
   v=predicate()
   if v:return v
  except (FileNotFoundError,PermissionError,json.JSONDecodeError):pass
  time.sleep(.025)
 raise AssertionError('Timed out waiting for native servo evidence')
def command(n,c):
 rows=commands[n];rows.append({'id':len(rows)+1,'command':c});target=out/(n+'.commands.json');tmp=target.with_suffix('.tmp');tmp.write_text(json.dumps(rows));until=time.monotonic()+2
 while True:
  try:os.replace(tmp,target);return
  except PermissionError:
   if time.monotonic()>until:raise
   time.sleep(.025)
def launch(n,mode,code=None):
 config=out/(n+'.config.json');config.write_text(json.dumps({'service':url,'mode':mode,'code':code,'peer':n*4,'name':n,'sharedTracks':True,'durationMs':42000 if n!='c' else 20000}));commands[n]=[]
 clients[n]=subprocess.Popen([str(exe),'--shared-mixer-probe',str(config),str(out/(n+'.json'))],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(n+'-profile'))},creationflags=subprocess.CREATE_NO_WINDOW)
 wait(lambda:report(n)['audioReady'] and report(n)['recording'] and state(n)['phase']=='joined')
def difference(a,b):
 x,y=deck(a),deck(b);at=max(x['sessionAtPosition'],y['sessionAtPosition']);return (x['position']+(at-x['sessionAtPosition'])*x['rate']/1000-y['position']-(at-y['sessionAtPosition'])*y['rate']/1000)*1000
try:
 url=json.loads(service.stdout.readline())['url'];launch('a','host');code=state('a')['room'];launch('b','join',code);wait(lambda:state('b')['clockSynced'])
 command('a',{'t':'load','deck':0,'source':str(source),'preparation':prepared});wait(lambda:deck('a')['ready'] and deck('b')['ready']);command('a',{'t':'play','deck':0});wait(lambda:deck('a')['nativePlaying'] and deck('b')['nativePlaying']);time.sleep(3.2)
 assert servo('a')['samples']>30 and servo('b')['samples']>30
 assert servo('a')['snaps']==servo('b')['snaps']==0;evidence['healthy']={n:servo(n) for n in clients};baseline=abs(difference('a','b'));assert baseline<5
 facts=state('a')['deckFacts'];snaps=servo('b')['snaps'];command('b',{'t':'servo-fault','deck':0,'offset':-.004})
 wait(lambda:servo('b')['trims']>0 and servo('b')['trim']>1.000002,5);wait(lambda:servo('b')['reportedTrim'] and servo('b')['reportedTrim']>1.000002)
 small=servo('b');assert .9997<=small['trim']<=1.0003 and small['snaps']==snaps;assert state('a')['deckFacts']==facts;evidence['smallDriftTrim']=small
 command('b',{'t':'servo-fault','deck':0,'offset':.15});wait(lambda:servo('b')['maximumDriftMs']>100);wait(lambda:servo('b')['snaps']>snaps and abs(servo('b')['driftMs'])<5,5);assert abs(difference('a','b'))<8;evidence['largeDriftSnap']=servo('b');assert state('a')['deckFacts']==facts
 snaps=servo('b')['snaps'];deferred=servo('b')['deferred'];command('b',{'t':'servo-clock-step'});command('b',{'t':'servo-fault','deck':0,'offset':.15});wait(lambda:servo('b')['deferred']>deferred,2);assert servo('b')['snaps']==snaps;evidence['recentStepDefersSnap']=servo('b')
 wait(lambda:servo('b')['snaps']>snaps and abs(servo('b')['driftMs'])<5,5);evidence['afterStepRecovery']=servo('b')
 snaps=servo('b')['snaps'];ignored=servo('b')['ignoredJog'];command('b',{'t':'servo-native-jog','deck':0,'active':True});wait(lambda:servo('b')['ignoredJog']>ignored);time.sleep(.8);assert servo('b')['snaps']==snaps;evidence['nativeJogGate']=servo('b')
 command('b',{'t':'servo-native-jog','deck':0,'active':False});wait(lambda:servo('b')['snaps']>snaps and abs(servo('b')['driftMs'])<5,6);evidence['afterJogRecovery']=servo('b');assert state('a')['deckFacts']==facts
 command('a',{'t':'handoff','peer':'bbbb'});wait(lambda:state('b')['authority']=='bbbb');command('a',{'t':'disconnect'});wait(lambda:state('b')['peers']==0);launch('c','join',code)
 wait(lambda:deck('c')['ready'] and deck('c')['nativePlaying'] and servo('c')['samples']>10);time.sleep(.4);successor=abs(difference('b','c'));assert successor<8
 evidence['authoritySuccession']={'differenceMs':successor,'b':servo('b'),'c':servo('c'),'newClient':deck('c')};assert state('b')['deckFacts']==state('c')['deckFacts']==facts
 (out/'events.json').write_text(json.dumps(evidence,indent=2))
 for n,proc in clients.items():assert proc.wait(timeout=45)==0
 recordings={}
 for n in clients:
  r=report(n);assert r['status']=='CAPTURED' and not r['errors'] and r['mainsPeak']==0 and r['nativeServoDropped']==0,r
  assert r['recordingReport']['droppedFrames']==0 and r['recordingReport']['acceptedFrames']==r['recordingReport']['writtenFrames']>0
  raw=(out/(n+'.wav')).read_bytes();at=12;chunks={}
  while at+8<=len(raw):key,size=struct.unpack_from('<4sI',raw,at);chunks[key]=raw[at+8:at+8+size];at+=8+size+(size&1)
  samples=array.array('f');samples.frombytes(chunks[b'data']);assert samples and all(math.isfinite(x) for x in samples);rms=math.sqrt(sum(x*x for x in samples)/len(samples));assert rms>1e-4
  assert len(samples)//2==r['recordingReport']['writtenFrames'];recordings[n]={'frames':len(samples)//2,'rms':rms}

 result={'status':'PASS','recordings':recordings,'healthyNativeDifferenceMs':baseline,'successorNativeDifferenceMs':successor,'smallDriftTrim':small,'checks':['raw native render-frame feedback active','healthy playback does not snap','small drift issues bounded trim and engine reports it','large native cursor error snaps back to existing anchor','recent clock-step guard defers correction','native jog telemetry suppresses servo','recovery after jog','host handoff/uploader departure/new native client recovers track and timeline','correction does not emit shared transport facts','zero overflow in bounded telemetry queue','silent native outputs and independent programme recordings'],'scope':'Actual native engines and three clients, two connected at once, isolated same-PC service; deliberately injected local cursor faults, no record-offset correction','WANTested':False,'physicalListeningTested':False}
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
