"""Native shared loop controls and raw playback evidence; silent same-PC relay."""
import argparse,array,base64,hashlib,json,math,os,pathlib,shutil,struct,subprocess,tempfile,time,wave
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);a=p.parse_args();exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);root=pathlib.Path(__file__).resolve().parents[2]
source=out/'loop-track.wav';data=array.array('h')
for i in range(24000*8):
 t=i/24000;v=int(14000*(.5*math.sin(2*math.pi*220*t)+.2*math.sin(2*math.pi*440*t)));data.extend((v,int(v*.8)))
with wave.open(str(source),'wb') as f:f.setnchannels(2);f.setsampwidth(2);f.setframerate(24000);f.writeframes(data.tobytes())
prepared={'prepared':True,'bpm':120.,'firstBeatSec':0.,'key':'6A','title':'Loop acceptance','variable':False,'beats':[],'threeBand':base64.b64encode(bytes([30,60,90])*100).decode(),'rgb':'','hotCues':[{'hotCue':1,'timeSec':1.,'loopTimeSec':2.,'comment':'Loop','color':{'r':12,'g':34,'b':56}},{'hotCue':2,'timeSec':3.,'comment':'Point','color':{'r':70,'g':80,'b':90}}]}
service=subprocess.Popen([str(exe.parent/'node.exe'),str(root/'native-frontend/tools/room-test-service.mjs')],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=(out/'service.log').open('w'),creationflags=subprocess.CREATE_NO_WINDOW)
clients={};commands={};evidence={}
def report(name):
 until=time.monotonic()+2
 while True:
  try:return json.loads((out/(name+'.json')).read_text(encoding='utf-8'))
  except (FileNotFoundError,PermissionError,json.JSONDecodeError):
   if time.monotonic()>until:raise
   time.sleep(.01)
def deck(name):return report(name)['decks'][0]
def state(name):return report(name)['session']
def wait(test,seconds=14):
 until=time.monotonic()+seconds
 while time.monotonic()<until:
  try:
   value=test()
   if value:return value
  except (FileNotFoundError,PermissionError,json.JSONDecodeError,KeyError):pass
  time.sleep(.025)
 raise AssertionError('Timed out waiting for shared loop state')
def command(name,value):
 commands[name].append({'id':len(commands[name])+1,'command':value});dest=out/(name+'.commands.json');tmp=dest.with_suffix('.tmp');tmp.write_text(json.dumps(commands[name]));until=time.monotonic()+2
 while True:
  try:os.replace(tmp,dest);return
  except PermissionError:
   if time.monotonic()>until:raise
   time.sleep(.01)
def launch(name,mode,code=None,duration=58000):
 config=out/(name+'.config.json');config.write_text(json.dumps({'service':url,'mode':mode,'code':code,'peer':name*4,'name':name,'durationMs':duration,'sharedTracks':True,**({'seedSolo':{'deck':2,'source':str(source),'preparation':prepared,'cuePoint':1.25,'loop':{'active':True,'hasLoop':True,'start':.5,'end':1.,'beats':1.,'pending':None}}} if name=='a' else {})}));commands[name]=[]
 clients[name]=subprocess.Popen([str(exe),'--shared-mixer-probe',str(config),str(out/(name+'.json'))],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(name+'-profile'))},creationflags=subprocess.CREATE_NO_WINDOW)
 wait(lambda:report(name)['audioReady'] and report(name)['recording'] and state(name)['phase']=='joined')
def loop_state(name,active,start=None,end=None):
 l=deck(name)['loopAtNow'];return isinstance(l,dict) and l['active']==active and (start is None or abs(l['start']-start)<1e-5) and (end is None or abs(l['end']-end)<1e-5)
def folded(pos,rate,l):
 if l and l['active'] and ((rate>=0 and pos>=l['end']) or (rate<0 and pos<l['start'])):return l['start']+(pos-l['start'])%(l['end']-l['start'])
 return pos
def capture(label,seconds=.8,names=('a','b')):
 rows=[];until=time.monotonic()+seconds
 while time.monotonic()<until:
  rs={n:report(n) for n in names};samples={}
  for n,r in rs.items():
   d=r['decks'][0];at=r['session']['sessionNow']+(d['rawHostNs']-r['nativeNowNs'])/1e6
   samples[n]={'at':at,'raw':d['rawPosition'],'rate':d['rate'],'global':d['position'],'loop':d['loopAtNow'],'visible':d['uiPosition'],'playing':d['nativePlaying'],'servo':r['servo'][0],'rawAfterTransport':isinstance(d['transportAtNow'],dict) and at>=d['transportAtNow']['at'],'globalAfterGeometry':not isinstance(d['loopAtNow'],dict) or d['sessionAtPosition']>=d['loopAtNow']['at'],'expectedGlobal':folded(d['rawPosition']+(d['nativeNs']-d['rawHostNs'])*d['rate']/1e9,d['rate'],d['loopAtNow'])}
  at=max(v['at'] for v in samples.values());aligned={n:v['raw']+(at-v['at'])*v['rate']/1000 for n,v in samples.items()};difference=(max(aligned.values())-min(aligned.values()))*1000
  rows.append({'at':at,'steady':all(v['rawAfterTransport'] and v['globalAfterGeometry'] for v in samples.values()),'differenceMs':difference,'raw':aligned,'samples':samples});time.sleep(.1)
 evidence[label]=rows
 steady=[r for r in rows if r['steady']]
 assert steady and max(r['differenceMs'] for r in steady)<25,(label,rows)
 assert all(v['playing'] for r in rows for v in r['samples'].values()),(label,'Playback stopped')
 assert all(abs(v['global']-v['expectedGlobal'])<.025 for r in steady for v in r['samples'].values()),(label,'Geometry does not match native folded position')
 return rows
try:
 url=json.loads(service.stdout.readline())['url'];launch('a','host');launch('b','join',state('a')['room']);wait(lambda:state('a')['compatiblePeers']==1 and state('b')['clockSynced'])
 wait(lambda:all(report(n)['decks'][2]['ready'] and report(n)['decks'][2]['loop']['active'] and report(n)['decks'][2]['loop']['start']==.5 and report(n)['decks'][2]['mainCuePoint']==1.25 for n in ('a','b')));evidence['soloLoopSeed']={n:report(n)['decks'][2] for n in ('a','b')}
 command('a',{'t':'load','deck':0,'source':str(source),'preparation':prepared});wait(lambda:all(deck(n)['ready'] and deck(n)['cueA']==1. for n in clients))
 for n in clients:command(n,{'t':'quantize','deck':0,'on':False})
 command('a',{'t':'seek','deck':0,'position':1.});wait(lambda:all(abs(deck(n)['position']-1)<.005 for n in clients));command('a',{'t':'manual-in','deck':0});wait(lambda:all(deck(n)['loop']['pending']==1. for n in clients))
 command('b',{'t':'seek','deck':0,'position':2.});wait(lambda:all(abs(deck(n)['position']-2)<.005 for n in clients));command('b',{'t':'manual-out','deck':0});wait(lambda:all(loop_state(n,True,1.,2.) for n in clients));evidence['manualCrossDj']={n:deck(n) for n in clients}
 command('a',{'t':'play','deck':0});wait(lambda:all(deck(n)['nativePlaying'] for n in clients));time.sleep(.35);rows=capture('manualWraps',2.2);assert max(v['raw'] for r in rows for v in r['samples'].values())>3
 assert all(1-.01<=v['global']<=2+.01 and 1-.05<=v['visible']<=2+.05 for r in rows for v in r['samples'].values())
 command('b',{'t':'loop-resize','deck':0,'factor':.5});wait(lambda:all(loop_state(n,True,1.,1.5) for n in clients));time.sleep(.2);capture('resized')
 command('a',{'t':'loop-adjust','deck':0,'boundary':2,'position':1.75});wait(lambda:all(loop_state(n,True,1.,1.75) for n in clients));time.sleep(.2);capture('adjusted')
 command('b',{'t':'reloop','deck':0});wait(lambda:all(loop_state(n,False,1.,1.75) for n in clients));time.sleep(.2);rows=capture('exited');assert all(v['global']<4. for r in rows for v in r['samples'].values()),'Exit jumped to unfolded raw position'
 command('a',{'t':'reloop','deck':0});wait(lambda:all(loop_state(n,True,1.,1.75) for n in clients));time.sleep(.2);capture('relooped')
 command('b',{'t':'hot','deck':0,'slot':0});wait(lambda:all(loop_state(n,True,1.,2.) for n in clients));time.sleep(.2);capture('hotLoop')
 command('a',{'t':'hot','deck':0,'slot':1});wait(lambda:all(loop_state(n,False) for n in clients));time.sleep(.15);capture('normalHot',.35)
 command('a',{'t':'auto-loop','deck':0});wait(lambda:all(loop_state(n,True) for n in clients));time.sleep(.3);capture('automatic')
 command('b',{'t':'reconnect'});wait(lambda:state('b')['phase']=='reconnecting');wait(lambda:state('b')['phase']=='joined' and state('b')['compatiblePeers']==1);time.sleep(.4);capture('reconnected')
 wait(lambda:all(deck(n)['rawPosition']>9. for n in clients),12);evidence['beforeRestart']={n:deck(n) for n in clients};facts=state('a')['deckFacts'];command('b',{'t':'restart-audio'});wait(lambda:not report('b')['audioReady']);wait(lambda:report('b')['audioReady'] and deck('b')['ready'] and deck('b')['nativePlaying']);time.sleep(.5);capture('coldUnfoldedRestart');assert state('a')['deckFacts']==facts,'Cold restart authored new shared state'
 evidence['afterRestart']={n:deck(n) for n in clients};assert deck('b')['rawPosition']>8.,'Cold restart folded/clamped raw anchor'
 # Earlier pending geometry must execute before a later intent; superseded
 # future tails must not return after a newer earlier action.
 def geometry(start,end):return {'active':True,'hasLoop':True,'start':start,'end':end,'beats':(end-start)*2,'pending':None}
 at=state('a')['sessionNow'];command('a',{'t':'loop-edit','deck':0,'state':geometry(1.,1.5),'at':at+650});command('a',{'t':'loop-edit','deck':0,'state':geometry(2.,2.5),'at':at+1550})
 wait(lambda:all(loop_state(n,True,1.,1.5) for n in ('a','b')));time.sleep(.15);capture('firstPending',.35)
 wait(lambda:all(loop_state(n,True,2.,2.5) for n in ('a','b')));time.sleep(.15);capture('laterPending',.35)
 at=state('a')['sessionNow'];command('a',{'t':'loop-edit','deck':0,'state':geometry(.5,1.),'at':at+1700});command('a',{'t':'loop-edit','deck':0,'state':geometry(2.5,3.),'at':at+500})
 wait(lambda:all(loop_state(n,True,2.5,3.) for n in ('a','b')));time.sleep(1.4);capture('cancelledFuture',.4);assert all(loop_state(n,True,2.5,3.) for n in ('a','b'))
 at=state('a')['sessionNow']+500;command('a',{'t':'loop-edit','deck':0,'state':geometry(1.,1.5),'at':at});command('b',{'t':'loop-edit','deck':0,'state':geometry(2.,2.5),'at':at})
 wait(lambda:all(loop_state(n,True,2.,2.5) and deck(n)['loopAtNow']['peer']=='bbbb' for n in ('a','b')));time.sleep(.2);capture('competingAuthors')
 command('a',{'t':'handoff','peer':'bbbb'});wait(lambda:state('b')['authority']=='bbbb');command('a',{'t':'disconnect'});wait(lambda:state('b')['peers']==0)
 launch('c','join',state('b')['room'],25000);wait(lambda:deck('c')['ready'] and deck('c')['nativePlaying'] and loop_state('c',True,2.,2.5));time.sleep(.4);capture('successorRecovery',1.2,('b','c'));assert deck('c')['rawPosition']>8. and deck('c')['sharedAnalysis']
 evidence['successor']={n:deck(n) for n in ('b','c')}
 (out/'events.json').write_text(json.dumps(evidence,indent=2))
 for proc in clients.values():assert proc.wait(timeout=68)==0
 recordings={}
 for n in clients:
  r=report(n);assert r['status']=='CAPTURED' and not r['errors'] and r['mainsPeak']==0 and r['nativeServoDropped']==0,r
  raw=(out/(n+'.wav')).read_bytes();at=12;chunks={}
  while at+8<=len(raw):key,size=struct.unpack_from('<4sI',raw,at);chunks[key]=raw[at+8:at+8+size];at+=8+size+(size&1)
  samples=array.array('f');samples.frombytes(chunks[b'data']);assert samples and all(math.isfinite(v) for v in samples);rms=math.sqrt(sum(v*v for v in samples)/len(samples));assert rms>1e-4
  assert r['recordingReport']['droppedFrames']==0 and r['recordingReport']['acceptedFrames']==r['recordingReport']['writtenFrames']==len(samples)//2
  assert sum(v['snaps'] for v in r['servo'])==0,r['servo']
  recordings[n]={'frames':len(samples)//2,'rms':rms,'servoSamples':sum(v['samples'] for v in r['servo']),'servoSnaps':sum(v['snaps'] for v in r['servo'])}
 # Inspect actual emitted native commands, not only model convergence.
 traces={n:[r for r in report(n)['nativeProtocol'] if r['direction']=='sent'] for n in clients};pairs={}
 for n,sent in traces.items():
  paired=[]
  for i,row in enumerate(sent):
   m=row['message']
   if m['t']!='transport':continue
   if any(p['epoch']==row['epoch'] and p['message']['t']=='loop' and p['message']['at_ns']==m['at_ns'] for p in sent[:i]):paired.append(row)
  pairs[n]=paired
  if n in ('b','c'):
   cold=[r for r in paired if r['message']['pos']>8.];assert cold and all(not r['message']['immediate'] and r['frameAnchor']>0 for r in cold),(n,'Cold restoration missing ordered geometry/raw anchor',sent)
 for origin,remote,pos in [('a','b',3.),('b','a',1.)]:
  def matches(name):return [r for r in traces[name] if r['message']['t']=='transport' and r['message']['playing'] and abs(r['message']['pos']-pos)<1e-8 and not r['message']['seamless']]
  assert any(r['message']['immediate'] for r in matches(origin)),(origin,'Local hot jump lost immediate launch')
  assert any(not r['message']['immediate'] for r in matches(remote)),(remote,'New remote hot jump inherited replay flags')
 (out/'native-command-proof.json').write_text(json.dumps({'status':'PASS','sameTimestampLoopTransportPairs':pairs,'localAndRemoteHotLaunchFlagsVerified':True,'coldUnfoldedReadinessVerified':True},indent=2))
 result={'status':'PASS','maximumRawDifferenceMs':max(r['differenceMs'] for rows in evidence.values() if isinstance(rows,list) for r in rows if r['steady']),'transientSampleCount':sum(not r['steady'] for rows in evidence.values() if isinstance(rows,list) for r in rows),'recordings':recordings,'checks':['paused Solo loop survives room hosting','manual IN/OUT across DJs','unfolded native wraps','shared resize','boundary adjustment resolved landing','exit after wrap','retained reloop','atomic hot-loop/normal-hot target','auto loop','reconnect','cold restart beyond source duration','current and later queued geometry','new earlier action cancels superseded future tail','simultaneous author tie-break','host succession and new client raw recovery','raw servo active through loops without corrective snaps','actual native geometry/transport timestamp ordering and launch flags'],'scope':'Three real native apps, two connected at once, isolated same-PC application relay, hold=0/mainOut=0','WANTested':False,'physicalListeningTested':False}
 (out/'result.json').write_text(json.dumps(result,indent=2));print(json.dumps(result,indent=2))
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
