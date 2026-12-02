"""Actual shared Master Tempo controls and pitch response; silent isolated relay."""
import argparse,array,base64,json,math,os,pathlib,shutil,struct,subprocess,tempfile,time,wave
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);a=p.parse_args();exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);root=pathlib.Path(__file__).resolve().parents[2]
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
 raise AssertionError('Timed out waiting for shared Master Tempo')
def command(n,c):
 commands[n].append({'id':len(commands[n])+1,'command':c});p=out/(n+'.commands.json');tmp=p.with_suffix('.tmp');tmp.write_text(json.dumps(commands[n]));end=time.monotonic()+2
 while True:
  try:os.replace(tmp,p);return
  except PermissionError:
   if time.monotonic()>end:raise
   time.sleep(.01)
def launch(n,mode,code=None,duration=None):
 if duration is None:duration=60000
 config=out/(n+'.config.json');config.write_text(json.dumps({'service':url,'mode':mode,'code':code,'peer':n*4,'name':n,'durationMs':duration,'sharedTracks':True}));commands[n]=[];clients[n]=subprocess.Popen([str(exe),'--shared-mixer-probe',str(config),str(out/(n+'.json'))],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(n+'-profile'))},creationflags=subprocess.CREATE_NO_WINDOW);wait(lambda:report(n)['audioReady'] and report(n)['recording'] and state(n)['phase']=='joined')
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
def mt(n,deck=0):return report(n)['decks'][deck]['masterTempo']
def spectrum(label,names=('a','b')):
 for n in names:command(n,{'t':'begin-capture'})
 time.sleep(.85)
 for n in names:command(n,{'t':'finish-capture','save':True})
 wait(lambda:all((out/(n+'-capture.f32')).exists() for n in names))
 time.sleep(.2);rows={}
 for n in names:
  values=array.array('f');values.frombytes((out/(n+'-capture.f32')).read_bytes());assert len(values)>24000 and all(math.isfinite(v) for v in values)
  # Tap channel zero at the native test endpoint's verified 48 kHz rate.
  def amplitude(hz):
   omega=2*math.pi*hz/48000;co=2*math.cos(omega);x=y=0.
   for v in values:x,y=v+co*x-y,x
   return 2*math.sqrt(max(0,x*x+y*y-co*x*y))/len(values)
  rows[n]={'frames':len(values),'rms':math.sqrt(sum(v*v for v in values)/len(values)),'at220':amplitude(220),'at264':amplitude(264)}
  (out/(label+'-'+n+'.f32')).write_bytes(values.tobytes());(out/(n+'-capture.f32')).unlink()
 evidence[label]=rows;return rows
try:
 url=json.loads(service.stdout.readline())['url'];launch('a','host');launch('b','join',state('a')['room']);wait(lambda:state('b')['clockSynced'] and state('a')['compatiblePeers']==1)
 command('a',{'t':'load','deck':0,'source':str(source),'preparation':prepared});wait(lambda:all(d(n)['ready'] for n in clients));time.sleep(.4);assert all(mt(n) for n in clients)
 command('a',{'t':'master-tempo','deck':0,'on':False});wait(lambda:all(not mt(n) for n in clients));command('a',{'t':'rate','deck':0,'value':1.2});wait(lambda:all(abs(d(n)['rate']-1.2)<1e-8 for n in clients));command('a',{'t':'play','deck':0});wait(lambda:all(d(n)['nativePlaying'] for n in clients));time.sleep(1.)
 off=spectrum('mtOff');assert all(x['rms']>1e-4 and x['at264']>x['at220']*5 and x['at264']>.01 for x in off.values()),off;capture('offAlignment')
 command('b',{'t':'master-tempo','deck':0,'on':True});wait(lambda:all(mt(n) for n in clients));time.sleep(1.1);on=spectrum('mtOn');assert all(x['at220']>x['at264']*5 and x['at220']>.01 for x in on.values()),on;capture('onAlignment')
 # Empty-deck settings are booth state, not track metadata.
 command('b',{'t':'master-tempo','deck':2,'on':False});wait(lambda:all(not mt(n,2) and mt(n,1) and mt(n,3) for n in clients))
 # Both authors can edit; same-time conflicts use the preserved peer tie-break.
 at=state('a')['sessionNow'];command('a',{'t':'control','path':'deck0.masterTempo','value':1,'at':at});command('b',{'t':'control','path':'deck0.masterTempo','value':0,'at':at});wait(lambda:all(not mt(n) for n in clients));time.sleep(.4);evidence['contention']={n:report(n) for n in clients}
 command('b',{'t':'reconnect'});wait(lambda:state('b')['phase']=='reconnecting');command('a',{'t':'master-tempo','deck':0,'on':True});wait(lambda:mt('a'));wait(lambda:state('b')['phase']=='joined' and state('b')['clockSynced'] and mt('b') and not mt('b',2));time.sleep(.5);evidence['reconnect']={n:report(n) for n in clients}
 command('b',{'t':'restart-audio'});wait(lambda:not report('b')['audioReady']);wait(lambda:report('b')['audioReady'] and d('b')['ready'] and d('b')['nativePlaying'] and mt('b'));time.sleep(1.2);cold=spectrum('coldRestart');assert all(x['at220']>x['at264']*5 and x['at220']>.01 for x in cold.values()),cold;capture('coldAlignment')
 command('a',{'t':'disconnect'});wait(lambda:state('b')['authority']=='bbbb');launch('c','join',state('b')['room'],20000);wait(lambda:d('c')['ready'] and d('c')['nativePlaying'] and mt('c') and not mt('c',2));time.sleep(1.2);restored=spectrum('newPeer',('b','c'));assert all(x['at220']>x['at264']*5 and x['at220']>.01 for x in restored.values()),restored;capture('newPeerAlignment',.6,True,('b','c'))
 command('c',{'t':'master-tempo','deck':0,'on':False});wait(lambda:not mt('b') and not mt('c'));time.sleep(.8);last=spectrum('successorOff',('b','c'));assert all(x['at264']>x['at220']*5 and x['at264']>.01 for x in last.values()),last
 evidence['final']={n:report(n) for n in clients};(out/'events.json').write_text(json.dumps(evidence,indent=2))
 for proc in clients.values():assert proc.wait(timeout=65)==0
 recordings={}
 for n in clients:
  r=report(n);assert r['status']=='CAPTURED' and not r['errors'] and r['mainsPeak']==0 and r['nativeServoDropped']==r['nativeAnchorDropped']==0,r
  raw=(out/(n+'.wav')).read_bytes();at=12;chunks={}
  while at+8<=len(raw):key,size=struct.unpack_from('<4sI',raw,at);chunks[key]=raw[at+8:at+8+size];at+=8+size+(size&1)
  assert struct.unpack_from('<I',chunks[b'fmt '],4)[0]==48000
  values=array.array('f');values.frombytes(chunks[b'data']);assert values and all(math.isfinite(v) for v in values);rms=math.sqrt(sum(v*v for v in values)/len(values));assert rms>1e-4 and r['recordingReport']['droppedFrames']==0;recordings[n]={'frames':len(values)//2,'rms':rms}
 result={'status':'PASS','recordings':recordings,'spectra':{k:evidence[k] for k in ['mtOff','mtOn','coldRestart','newPeer','successorOff']},'maximumSteadyNativeDifferenceMs':max(x['differenceMs'] for k in ['offAlignment','onAlignment','coldAlignment','newPeerAlignment'] for x in evidence[k] if x['eligible']),'scope':'Actual native apps and audio; same-PC isolated application relay; hold=0/mainOut=0','WANTested':False,'physicalListeningMIDI':False};(out/'result.json').write_text(json.dumps(result,indent=2));print(json.dumps(result,indent=2))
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
