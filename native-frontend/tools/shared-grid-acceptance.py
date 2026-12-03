"""Actual shared live grid edits and musical recovery on isolated loopback."""
import argparse,array,base64,json,math,os,pathlib,shutil,struct,subprocess,tempfile,time,wave
p=argparse.ArgumentParser()
p.add_argument('--exe',required=True,type=pathlib.Path)
p.add_argument('--out',required=True,type=pathlib.Path)
p.add_argument('--scenario',choices=['constant','variable'],default='constant')
p.add_argument('--source-software',action='store_true',help='Use the compiled-in engine with device-free software output')
p.add_argument('--direct',action='store_true',help='Require direct peers without STUN in the source software run')
a=p.parse_args()
if a.direct and not a.source_software:p.error('--direct requires --source-software')
exe=a.exe.resolve(strict=True)
windows=os.name=='nt'
process_flags=subprocess.CREATE_NO_WINDOW if windows else 0
node=exe.parent/('node.exe' if windows else 'node')
if a.source_software and (exe.parent/('syzygy-engine-x64.exe' if windows else 'syzygy-engine')).exists():
 p.error('Use an isolated source-only build')
out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);root=pathlib.Path(__file__).resolve().parents[2]
source=out/'jog-track.wav';samples=array.array('h')
for i in range(24000*90):
 t=i/24000;v=int(16000*(.3*math.sin(2*math.pi*100*t)+.3*math.sin(2*math.pi*1000*t)+.3*math.sin(2*math.pi*6000*t)));samples.extend((v,int(v*.8)))
with wave.open(str(source),'wb') as f:f.setnchannels(2);f.setsampwidth(2);f.setframerate(24000);f.writeframes(samples.tobytes())
prepared={'prepared':True,'bpm':120.,'firstBeatSec':0.,'key':'6A','title':'Jog acceptance','variable':False,'beats':[],'threeBand':base64.b64encode(bytes([30,60,90])*100).decode(),'rgb':'','hotCues':[{'hotCue':1,'timeSec':2.,'comment':'Prepared cue','color':{'r':255,'g':40,'b':20}}]}
service=subprocess.Popen([str(node),str(root/'native-frontend/tools/room-test-service.mjs')],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=(out/'service.log').open('w'),creationflags=process_flags);clients={};commands={};evidence={}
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
def wait(test,seconds=10):
 end=time.monotonic()+seconds
 while time.monotonic()<end:
  try:
   v=test()
   if v:return v
  except (OSError,json.JSONDecodeError,KeyError,TypeError):pass
  time.sleep(.025)
 raise AssertionError('Timed out waiting for shared grid')
def command(n,c):
 commands[n].append({'id':len(commands[n])+1,'command':c});p=out/(n+'.commands.json');tmp=p.with_suffix('.tmp');tmp.write_text(json.dumps(commands[n]),encoding='utf-8');end=time.monotonic()+2
 while True:
  try:os.replace(tmp,p);return
  except PermissionError:
   if time.monotonic()>end:raise
   time.sleep(.01)
def launch(n,mode,code=None,duration=None):
 if duration is None:duration=60000
 settings={'service':url,'mode':mode,'code':code,'peer':n*4,'name':n,'durationMs':duration,'sharedTracks':True}
 if a.source_software:settings.update(sourceSoftware=True,sourceDirect=a.direct)
 config=out/(n+'.config.json')
 config.write_text(json.dumps(settings),encoding='utf-8')
 commands[n]=[]
 clients[n]=subprocess.Popen([str(exe),'--shared-mixer-probe',str(config),str(out/(n+'.json'))],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(n+'-profile'))},creationflags=process_flags)
 wait(lambda:report(n)['audioReady'] and report(n)['recording'] and state(n)['phase']=='joined')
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
prepared['title']='Shared grid acceptance'
if a.scenario=='variable':prepared['variable']=True;prepared['beats']=[{'timeSec':i*.51,'beatNumber':i%4+1} for i in range(170)]
original_hash=__import__('hashlib').sha256(source.read_bytes()).hexdigest()
def deck(n,i=0):return report(n)['decks'][i]
def grid(n,i=0):
 x=deck(n,i);return (round(x['gridBpm'],5),round(x['gridOrigin'],6),x['gridVariable'],x['gridBeatCount'])
def same(expected,names=('a','b'),i=0):return all(grid(n,i)==expected for n in names)
def input(n,action,value=None,i=0,fine=False):
 c={'t':'grid-input','deck':i,'action':action,'fine':fine}
 if value is not None:c['text' if isinstance(value,str) else 'value']=value
 command(n,c)
def patch(n,bpm,origin,variable=False,at=None,names=('a','b')):
 c={'t':'grid-edit','deck':0,'grid':{'bpm':bpm,'origin':origin,'variable':variable}}
 if at is not None:c['at']=at
 command(n,c);wait(lambda:all(abs(deck(p)['gridBpm']-bpm)<1e-5 and abs(deck(p)['gridOrigin']-origin)<1e-5 and deck(p)['gridVariable']==variable for p in names))
def transport_stamp(deck_report):
 return {k:deck_report['transportAtNow'][k] for k in ('peer','seq','at','pos','rate','playing')}
def stamp(n):return transport_stamp(deck(n))
def fixed(label,before,names=('a','b')):
 assert all(stamp(n)==before[n] and deck(n)['cueA']==2 and deck(n)['baseGridBpm']==120 for n in names),(label,{n:deck(n) for n in names});capture(label,.55,True,names)
def confirm_path(label,names=('a','b')):
 if not a.source_software:return
 expected='direct' if a.direct else 'relay'
 def matching_paths():
  paths={n:state(n)['transportPath'] for n in names}
  return paths if all(path==expected for path in paths.values()) else None
 evidence.setdefault('paths',{})[label]=wait(matching_paths)
def live_drag(n,delta,names=('a','b')):
 confirm_path('beforeLiveDrag',names)
 before={p:stamp(p) for p in names}
 origin=deck(n)['gridOrigin'];packets=deck(n)['gridPackets']
 if a.source_software:
  start={p:report(p) for p in names}
  assert all(r['recording'] and r['decks'][0]['nativePlaying'] for r in start.values())
 input(n,'dragStart')
 for k in range(1,41):input(n,'drag',delta*k/40)
 wait(lambda:all(abs(deck(p)['gridOrigin']-origin-delta)<1e-5 for p in names))
 assert all(stamp(p)==before[p] and deck(p)['nativePlaying'] for p in names)
 assert deck(n)['gridPackets']-packets<15,'Drag was not coalesced'
 if a.source_software:
  time.sleep(.2)
  end={p:report(p) for p in names}
  assert all(r['privateCue'][0]==(p=='b') and r['decks'][0]['nativePlaying'] for p,r in end.items())
  evidence['dragRecordingFrames']={p:[start[p]['recordingReport']['acceptedFrames'],
                                      end[p]['recordingReport']['acceptedFrames']] for p in names}
 evidence['liveBeforeRelease']={p:report(p) for p in names}
 input(n,'dragEnd')
 wait(lambda:all(abs(deck(p)['gridOrigin']-origin-delta)<1e-5 for p in names))

def check_drag_audio(samples,rate,frames):
 first,last=frames
 assert 0<=first<last<=len(samples)//2 and last-first>=rate*.15,frames
 window=max(1,rate//100)
 minimum=1.
 for offset in range(first,last-window+1,window):
  block=samples[2*offset:2*(offset+window)]
  rms=math.sqrt(sum(x*x for x in block)/len(block))
  minimum=min(minimum,rms)
 assert minimum>1e-3,(frames,minimum)
 return {'firstFrame':first,'framesAnalyzed':(last-first)//window*window,
         'windowFrames':window,'minimumStereoRms':minimum}

def check_sounding_loop():
 names=('a','b')
 start,end=4.,6.
 def seek_applied():
  decks={n:deck(n) for n in names}
  return decks if all(d['nativePlaying'] and d['transportAtNow']['pos']==4.5
                      and 4.45<=d['renderedPosition']<5.25 for d in decks.values()) else None
 command('a',{'t':'seek','deck':0,'position':4.5})
 before={n:transport_stamp(d) for n,d in wait(seek_applied).items()}
 assert before['a']==before['b'],before
 patch('b',126.,.65)
 # The raw servo coordinate can advance through the loop end. Actual
 # playback wraps at the loop boundary in the rendered coordinate.
 previous={n:deck(n)['renderedPosition'] for n in names}
 wraps={}
 def observe_wraps():
  for n in names:
   d=deck(n)
   position=d['renderedPosition']
   loop=d['loopAtNow']
   assert d['nativePlaying'] and loop['active'] and loop['start']==start and loop['end']==end
   assert transport_stamp(d)==before[n],(n,before[n],transport_stamp(d))
   assert start-.001<=position<=end+.001,(n,position)
   if previous[n]>5.5 and position<4.5:
    wraps[n]={'before':previous[n],'after':position}
   previous[n]=position
  return len(wraps)==len(names)
 wait(observe_wraps,4)
 evidence['soundingLoopWraps']=wraps
 patch('a',126.,.6)
 command('a',{'t':'loop-edit','deck':0,'state':{'active':False,'hasLoop':True,'start':start,'end':end,'beats':4.,'pending':None}})
 wait(lambda:all(not deck(n)['loopAtNow']['active'] for n in names))
 return {n:stamp(n) for n in names}
try:
 url=json.loads(service.stdout.readline())['url'];launch('a','host');launch('b','join',state('a')['room']);wait(lambda:state('b')['clockSynced'] and state('a')['compatiblePeers']==1)
 confirm_path('beforeLoad')
 if a.source_software:
  command('b',{'t':'monitor','field':'cue','deck':0,'on':True})
  wait(lambda:report('b')['privateCue'][0] and not report('a')['privateCue'][0])
 command('a',{'t':'load','deck':0,'source':str(source),'preparation':prepared});wait(lambda:all(d(n)['ready'] for n in clients));command('a',{'t':'seek','deck':0,'position':5.});wait(lambda:all(abs(deck(n)['position']-5)<.02 for n in clients));command('a',{'t':'play','deck':0});wait(lambda:all(deck(n)['nativePlaying'] for n in clients));time.sleep(.4);capture('baseline');baseline={n:stamp(n) for n in clients};expected=(120.,0.,a.scenario=='variable',170 if a.scenario=='variable' else 0);assert same(expected)
 input('a','dragStart')
 input('a','drag',.02)
 wait(lambda:same((120.,.02,expected[2],expected[3])))
 patch('b',132,.1)
 packets=deck('a')['gridPackets']
 input('a','drag',.04)
 input('a','dragEnd')
 wait(lambda:deck('a')['gridPackets']>packets and grid('a')==grid('b'))
 evidence['concurrentDragResult']={n:report(n) for n in clients}
 assert same((132.,.12,False,0)),{n:grid(n) for n in clients}
 fixed('concurrentDragRetainsRemoteGridEdit',baseline)
 input('a','reset');wait(lambda:same(expected))
 if a.scenario=='constant':
  input('a','bpm','124.');wait(lambda:same((124.,0.,False,0)));assert deck('a')['gridText']=='124.';input('b','earlier');wait(lambda:same((124.,-.001,False,0)));input('b','earlier',fine=True);wait(lambda:same((124.,-.0011,False,0)));input('a','later',fine=True);wait(lambda:same((124.,-.001,False,0)));input('a','later');wait(lambda:same((124.,0.,False,0)));fixed('buttonsPreserveTransport',baseline)
  input('b','beatOne');wait(lambda:deck('a')['gridOrigin']>5 and grid('a')==grid('b'));saved=grid('a');input('a','reset');wait(lambda:same((120.,0.,False,0)));input('a','undo');wait(lambda:same(saved));input('b','half');wait(lambda:deck('a')['gridBpm']==62 and grid('a')==grid('b'));input('b','double');wait(lambda:deck('a')['gridBpm']==124);input('a','reset');wait(lambda:same((120.,0.,False,0)));fixed('resetUndoPreserveTransport',baseline)
  at=state('a')['sessionNow']+1000;command('a',{'t':'scheduled-transport','deck':0,'pos':10.,'playing':True,'at':at});patch('b',122,.1);wait(lambda:all(deck(n)['position']>10 and deck(n)['transportAtNow']['at']==at for n in clients));time.sleep(.3);capture('futureUnaffected')
  command('a',{'t':'loop-edit','deck':0,'state':{'active':True,'hasLoop':True,'start':4.,'end':6.,'beats':4.,'pending':None}});wait(lambda:all(deck(n)['loopAtNow'] and deck(n)['loopAtNow']['active'] for n in clients));baseline={n:stamp(n) for n in clients};patch('a',126,.2);live_drag('b',.4);wait(lambda:same((126.,.6,False,0)));assert all(deck(n)['loopAtNow']['start']==4 and deck(n)['loopAtNow']['end']==6 for n in clients);fixed('liveLoopGrid',baseline)
  if a.source_software:baseline=check_sounding_loop()
 else:
  live_drag('a',.25);wait(lambda:same((120.,.25,True,170)));assert all(abs(deck(n)['gridFirstBeat']-.25)<1e-6 and abs(deck(n)['gridLastBeat']-(169*.51+.25))<1e-6 for n in clients);fixed('variableShiftPreservesTransport',baseline)
  input('a','half');time.sleep(.15);assert same((120.,.25,True,170));input('b','constant');wait(lambda:same((120.,.25,False,0)));input('b','undo');wait(lambda:same((120.,.25,True,170)));input('a','reset');wait(lambda:same((120.,0.,True,170)));input('a','undo');wait(lambda:same((120.,.25,True,170)));fixed('variableConversionUndo',baseline)
 previous=grid('a');command('a',{'t':'grid-midi','deck':0,'value':3.});wait(lambda:grid('a')==grid('b') and grid('a')!=previous);assert stamp('a')==baseline['a'] and not deck('a')['nativeJogging'];evidence['midiGrid']={n:report(n) for n in clients}
 # Same timestamp resolves competing whole-grid edits deterministically.
 at=state('a')['sessionNow'];old=state('a')['gridFacts'][0];command('a',{'t':'grid-edit','deck':0,'grid':{'bpm':128.,'origin':.3,'variable':False},'at':at});command('b',{'t':'grid-edit','deck':0,'grid':{'bpm':130.,'origin':.4,'variable':False},'at':at});wait(lambda:same((130.,.4,False,0)));command('a',{'t':'grid-replay','fact':old});command('b',{'t':'grid-replay','fact':old});time.sleep(.3);assert same((130.,.4,False,0));evidence['contention']={n:report(n) for n in clients}
 future_at=state('a')['sessionNow']+600;patch('b',130,.9,at=future_at);packets=deck('a')['gridPackets'];input('a','earlier');wait(lambda:deck('a')['gridPackets']>packets);assert same((130.,.9,False,0)),'Losing local optimistic edit remained visible';evidence['losingEdit']={n:report(n) for n in clients};wait(lambda:state('a')['sessionNow']>future_at+30)
 target=(126.,.6,False,0) if a.scenario=='constant' else (120.,.25,True,170);patch('a',target[0],target[1],target[2]);command('b',{'t':'restart-audio'});wait(lambda:not report('b')['audioReady']);wait(lambda:report('b')['audioReady'] and deck('b')['ready'] and deck('b')['nativePlaying'] and same(target));time.sleep(.4);capture('coldRecovery')
 command('b',{'t':'reconnect'});wait(lambda:state('b')['phase']=='reconnecting');patch('a',target[0],target[1]+.1,target[2],names=('a',));target=(target[0],round(target[1]+.1,6),target[2],target[3]);wait(lambda:state('b')['phase']=='joined' and state('b')['clockSynced'] and same(target));evidence['reconnect']={n:report(n) for n in clients}
 command('a',{'t':'handoff','peer':'bbbb'});wait(lambda:state('b')['authority']=='bbbb');command('a',{'t':'disconnect'});wait(lambda:state('b')['peers']==0);launch('c','join',state('b')['room'],20000);wait(lambda:deck('c')['ready'] and deck('c')['nativePlaying'] and same(target,('b','c')));time.sleep(.4);capture('newPeerRecovery',.55,True,('b','c'));evidence['newPeer']={n:report(n) for n in ('b','c')};assert deck('c')['baseGridBpm']==120
 confirm_path('afterHandoff',('b','c'))
 if a.scenario=='variable':assert abs(deck('c')['gridFirstBeat']-target[1])<1e-6 and abs(deck('c')['gridLastBeat']-(169*.51+target[1]))<1e-6
 # Deck isolation, active same-file personal metadata and replacement generations.
 command('c',{'t':'play','deck':0});wait(lambda:not deck('b')['nativePlaying'] and not deck('c')['nativePlaying']);personal={**prepared,'bpm':138.,'firstBeatSec':.9,'variable':False,'beats':[]};load_seq=deck('b')['transportAtNow']['loadSeq'];command('c',{'t':'load','deck':0,'source':str(source),'preparation':personal});wait(lambda:deck('c')['ready'] and same(target,('b','c')));assert deck('b')['transportAtNow']['loadSeq']==load_seq
 command('c',{'t':'load','deck':1,'source':str(source),'preparation':personal});wait(lambda:all(deck(n,1)['ready'] and deck(n,1)['gridBpm']==138 for n in ('b','c')));assert same(target,('b','c'))
 replacement=out/'replacement.wav';data=bytearray(source.read_bytes());data[-4]^=1;replacement.write_bytes(data);old=state('b')['gridFacts'][0];prepared2={**personal,'bpm':142.,'firstBeatSec':.33};command('c',{'t':'load','deck':0,'source':str(replacement),'preparation':prepared2});wait(lambda:all(deck(n)['ready'] and deck(n)['identity']!=original_hash and abs(deck(n)['gridOrigin']-.33)<1e-5 for n in ('b','c')));command('b',{'t':'grid-replay','fact':old});time.sleep(.25);assert same((142.,.33,False,0),('b','c'));patch('c',146,.41,names=('b','c'));command('c',{'t':'play','deck':0});wait(lambda:deck('b')['nativePlaying']);time.sleep(.3);capture('successorNewLoad',.55,True,('b','c'));evidence['final']={n:report(n) for n in clients}
 assert __import__('hashlib').sha256(source.read_bytes()).hexdigest()==original_hash
 for n in clients:assert not list((out/(n+'-profile')/'SyzygyNativePreview/grids-v1').glob('*.json')),'Shared edits wrote a private grid override'
 for f in state('b')['gridFacts']:assert 'beats' not in f['grid'] and len(json.dumps(f))<600
 (out/'events.json').write_text(json.dumps(evidence,indent=2),encoding='utf-8')
 for proc in clients.values():assert proc.wait(timeout=65)==0
 recordings={}
 for n in clients:
  r=report(n);assert r['status']=='CAPTURED' and not r['errors'] and r['mainsPeak']==0 and r['nativeServoDropped']==r['nativeAnchorDropped']==0,r
  if a.source_software:assert r['sourceSoftware'] and not r['audioDeviceOpened'] and not r['engineSimulation']
  raw=(out/(n+'.wav')).read_bytes();at=12;chunks={}
  while at+8<=len(raw):key,size=struct.unpack_from('<4sI',raw,at);chunks[key]=raw[at+8:at+8+size];at+=8+size+(size&1)
  values=array.array('f');values.frombytes(chunks[b'data']);assert values and all(math.isfinite(v) for v in values);rms=math.sqrt(sum(v*v for v in values)/len(values));assert rms>1e-4 and r['recordingReport']['droppedFrames']==0;recordings[n]={'frames':len(values)//2,'rms':rms}
  recording=r['recordingReport']
  assert recording['status']=='PASS' and recording['acceptedFrames']==recording['writtenFrames']==len(values)//2
  if a.source_software and n in evidence['dragRecordingFrames']:
   channels,rate=struct.unpack_from('<HI',chunks[b'fmt '],2)
   assert channels==2
   recordings[n]['liveDragAudio']=check_drag_audio(values,rate,evidence['dragRecordingFrames'][n])
 labels=['baseline','concurrentDragRetainsRemoteGridEdit','buttonsPreserveTransport','resetUndoPreserveTransport','futureUnaffected','liveLoopGrid','coldRecovery','newPeerRecovery','successorNewLoad'] if a.scenario=='constant' else ['baseline','concurrentDragRetainsRemoteGridEdit','variableShiftPreservesTransport','variableConversionUndo','coldRecovery','newPeerRecovery','successorNewLoad']
 result={'status':'PASS','scenario':a.scenario,'recordings':recordings,
         'maximumSteadyNativeDifferenceMs':max(row['differenceMs'] for k in labels for row in evidence[k] if row['eligible']),
         'noPrivateGridWrites':True,'sourceSoftware':a.source_software,
         'scope':'Source engine with software output and isolated same-PC signaling' if a.source_software else 'Native apps and engines on isolated same-PC relay',
         'WANTested':False,'physicalListeningMIDI':False}
 if a.source_software:result['paths']=evidence['paths']
 if 'soundingLoopWraps' in evidence:result['soundingLoopWraps']=evidence['soundingLoopWraps']
 (out/'result.json').write_text(json.dumps(result,indent=2),encoding='utf-8');print(json.dumps(result,indent=2))
except Exception as e:
 (out/'events.json').write_text(json.dumps(evidence,indent=2),encoding='utf-8');(out/'result.json').write_text(json.dumps({'status':'FAIL','error':str(e)},indent=2),encoding='utf-8');raise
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
