"""Actual shared Sound Color FX controls, four-channel audio and recovery; silent isolated relay."""
import argparse,array,base64,json,math,os,pathlib,shutil,struct,subprocess,tempfile,time,wave
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);a=p.parse_args();exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);root=pathlib.Path(__file__).resolve().parents[2]
source=out/'jog-track.wav';samples=array.array('h')
for i in range(24000*90):
 t=i/24000;v=int(16000*(.3*math.sin(2*math.pi*100*t)+.3*math.sin(2*math.pi*1000*t)+.3*math.sin(2*math.pi*6000*t)));samples.extend((v,int(v*.8)))
with wave.open(str(source),'wb') as f:f.setnchannels(2);f.setsampwidth(2);f.setframerate(24000);f.writeframes(samples.tobytes())
prepared={'prepared':True,'bpm':120.,'firstBeatSec':0.,'key':'6A','title':'Jog acceptance','variable':False,'beats':[],'threeBand':base64.b64encode(bytes([30,60,90])*100).decode(),'rgb':'','hotCues':[]}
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
def wait(test,seconds=10):
 end=time.monotonic()+seconds
 while time.monotonic()<end:
  try:
   v=test()
   if v:return v
  except (OSError,json.JSONDecodeError,KeyError,TypeError):pass
  time.sleep(.025)
 raise AssertionError('Timed out waiting for shared Color FX')
def command(n,c):
 commands[n].append({'id':len(commands[n])+1,'command':c});p=out/(n+'.commands.json');tmp=p.with_suffix('.tmp');tmp.write_text(json.dumps(commands[n]),encoding='utf-8');end=time.monotonic()+2
 while True:
  try:os.replace(tmp,p);return
  except PermissionError:
   if time.monotonic()>end:raise
   time.sleep(.01)
def launch(n,mode,code=None,duration=None):
 if duration is None:duration=60000
 config=out/(n+'.config.json');config.write_text(json.dumps({'service':url,'mode':mode,'code':code,'peer':n*4,'name':n,'durationMs':duration,'sharedTracks':True}),encoding='utf-8');commands[n]=[];clients[n]=subprocess.Popen([str(exe),'--shared-mixer-probe',str(config),str(out/(n+'.json'))],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(n+'-profile'))},creationflags=subprocess.CREATE_NO_WINDOW);wait(lambda:report(n)['audioReady'] and report(n)['recording'] and state(n)['phase']=='joined')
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
def cc(n):return report(n)['colorControls']
def choose(n,index,names=('a','b')):
 target=-1 if cc(n)['scfx.type']==index else index;command(n,{'t':'color-select','index':index});wait(lambda:all(cc(p)['scfx.type']==target for p in names))
def param(n,value,names=('a','b')):
 command(n,{'t':'color-param','value':value});wait(lambda:all(abs(cc(p)['scfx.param']-value)<.001 for p in names))
def control(n,path,value,names=('a','b')):
 command(n,{'t':'ui-control','path':path,'value':value});wait(lambda:all(any(x['path']==path and abs(x['value']-value)<.001 for x in state(p)['controls']) for p in names))
def spectrum(label,names=('a','b'),allow_silent=False):
 for n in names:command(n,{'t':'begin-capture'})
 time.sleep(.55)
 for n in names:command(n,{'t':'finish-capture','save':True})
 wait(lambda:all((out/(n+'-capture.f32')).exists() for n in names));time.sleep(.15);rows={}
 for n in names:
  values=array.array('f');values.frombytes((out/(n+'-capture.f32')).read_bytes());assert len(values)>12000 and all(math.isfinite(v) for v in values) and max(abs(v) for v in values)<2
  def amplitude(hz):
   co=2*math.cos(2*math.pi*hz/48000);x=y=0.
   for v in values:x,y=v+co*x-y,x
   return 2*math.sqrt(max(0,x*x+y*y-co*x*y))/len(values)
  rows[n]={'frames':len(values),'rms':math.sqrt(sum(v*v for v in values)/len(values)),'tones':[amplitude(hz) for hz in [100,1000,6000]]};assert allow_silent or rows[n]['rms']>1e-5
  (out/(label+'-'+n+'.f32')).write_bytes(values.tobytes());(out/(n+'-capture.f32')).unlink()
 evidence[label]=rows;return rows
try:
 url=json.loads(service.stdout.readline())['url'];launch('a','host');launch('b','join',state('a')['room']);wait(lambda:state('b')['clockSynced'] and state('a')['compatiblePeers']==1 and cc('a')==cc('b'))
 command('a',{'t':'load','deck':0,'source':str(source),'preparation':prepared});wait(lambda:all(d(n)['ready'] for n in clients));command('a',{'t':'play','deck':0});wait(lambda:all(d(n)['nativePlaying'] for n in clients));control('a','ch0.fader',1);time.sleep(.4);dry=spectrum('dry');assert all(cc(n)['scfx.type']==5 for n in clients)
 control('a','ch0.color',.15);time.sleep(.4);low=spectrum('filterLow');assert all(low[n]['tones'][2]<dry[n]['tones'][2]*.2 and low[n]['tones'][0]>dry[n]['tones'][0]*.3 for n in clients),(dry,low)
 control('b','ch0.color',.85);time.sleep(.3);high=spectrum('filterHigh');assert all(high[n]['tones'][0]<dry[n]['tones'][0]*.2 and high[n]['tones'][2]>dry[n]['tones'][2]*.3 for n in clients),(dry,high)
 control('a','ch0.color',.283);param('a',0);time.sleep(.3);qlo=spectrum('paramLow');param('b',1);time.sleep(.3);qhi=spectrum('paramHigh');assert all(qhi[n]['tones'][1]>qlo[n]['tones'][1]*1.3 for n in clients),(qlo,qhi)
 choose('b',5);time.sleep(.3);off=spectrum('typeOff');assert all(.8<off[n]['rms']/dry[n]['rms']<1.2 for n in clients),off
 control('a','ch0.color',.2);param('a',.7)
 for index in range(6):
  choose('a',index);time.sleep(.7);spectrum('type'+str(index))
 # Verify the global selection/parameter apply to each actual software strip.
 for i in range(1,4):command('a',{'t':'load','deck':i,'source':str(source),'preparation':prepared})
 wait(lambda:all(all(x['ready'] for x in report(n)['decks']) for n in clients))
 for i in range(1,4):command('a',{'t':'play','deck':i});control('a','ch'+str(i)+'.color',.15)
 control('a','ch0.color',.15)
 for i in range(4):
  for k in range(4):control('a','ch'+str(k)+'.fader',1 if i==k else 0)
  time.sleep(.2);row=spectrum('isolatedStrip'+str(i));assert all(row[n]['tones'][2]<dry[n]['tones'][2]*.2 and row[n]['tones'][0]>dry[n]['tones'][0]*.2 for n in clients),row;choose('b',5);time.sleep(.2);bypass=spectrum('isolatedOff'+str(i));assert all(bypass[n]['tones'][2]>dry[n]['tones'][2]*.7 for n in clients),bypass;choose('a',5)
 choose('b',4)
 for k in range(4):control('a','ch'+str(k)+'.fader',0)
 time.sleep(.3);quiet=spectrum('allClosedNoise',allow_silent=True);assert all(x['rms']<1e-6 for x in quiet.values()),quiet
 control('a','ch0.fader',1);choose('b',5)
 at=state('a')['sessionNow'];command('a',{'t':'control','path':'scfx.type','value':0,'at':at});command('b',{'t':'control','path':'scfx.type','value':2,'at':at});wait(lambda:all(cc(n)['scfx.type']==2 for n in clients));evidence['contention']={n:report(n) for n in clients};choose('a',2);assert all(cc(n)['scfx.type']==-1 for n in clients);choose('a',5)
 command('b',{'t':'reconnect'});wait(lambda:state('b')['phase']=='reconnecting');param('a',.83,('a',));wait(lambda:state('b')['phase']=='joined' and state('b')['clockSynced'] and cc('a')==cc('b'));evidence['reconnect']={n:report(n) for n in clients}
 command('b',{'t':'restart-audio'});wait(lambda:not report('b')['audioReady']);wait(lambda:report('b')['audioReady'] and all(x['ready'] for x in report('b')['decks']) and d('b')['nativePlaying']);time.sleep(.7);cold=spectrum('coldFilter');assert all(x['tones'][2]<dry['b']['tones'][2]*.2 for x in cold.values()),cold
 choose('b',2);command('a',{'t':'disconnect'});wait(lambda:state('b')['authority']=='bbbb');launch('c','join',state('b')['room'],20000);wait(lambda:all(x['ready'] for x in report('c')['decks']) and d('c')['nativePlaying'] and cc('b')==cc('c'));time.sleep(.7);assert cc('c')['scfx.type']==2;spectrum('newPeerCrush',('b','c'));choose('c',5,('b','c'));time.sleep(.3);new=spectrum('newPeerFilter',('b','c'));assert all(x['tones'][2]<dry['b']['tones'][2]*.2 for x in new.values()),new;param('c',.4,('b','c'));choose('c',5,('b','c'));time.sleep(.5);final=spectrum('successorOff',('b','c'));assert all(.8<x['rms']/dry['b']['rms']<1.2 for x in final.values()),final;evidence['final']={n:report(n) for n in clients}
 (out/'events.json').write_text(json.dumps(evidence,indent=2),encoding='utf-8')
 for proc in clients.values():assert proc.wait(timeout=65)==0
 recordings={}
 for n in clients:
  r=report(n);assert r['status']=='CAPTURED' and not r['errors'] and r['mainsPeak']==0 and r['nativeServoDropped']==r['nativeAnchorDropped']==0,r
  raw=(out/(n+'.wav')).read_bytes();at=12;chunks={}
  while at+8<=len(raw):key,size=struct.unpack_from('<4sI',raw,at);chunks[key]=raw[at+8:at+8+size];at+=8+size+(size&1)
  assert struct.unpack_from('<I',chunks[b'fmt '],4)[0]==48000
  values=array.array('f');values.frombytes(chunks[b'data']);assert values and all(math.isfinite(v) for v in values);rms=math.sqrt(sum(v*v for v in values)/len(values));assert rms>1e-4 and r['recordingReport']['droppedFrames']==0;recordings[n]={'frames':len(values)//2,'rms':rms}
 result={'status':'PASS','recordings':recordings,'typeAudioCases':6,'isolatedSharedStrips':4,'filterRatios':{n:{'lowHighTone':low[n]['tones'][2]/dry[n]['tones'][2],'highLowTone':high[n]['tones'][0]/dry[n]['tones'][0],'paramResonance':qhi[n]['tones'][1]/qlo[n]['tones'][1]} for n in ('a','b')},'closedNoiseRMS':{n:x['rms'] for n,x in quiet.items()},'scope':'Actual native apps/audio; same-PC isolated application relay; hold=0/mainOut=0','WANTested':False,'physicalListeningMIDI':False};(out/'result.json').write_text(json.dumps(result,indent=2),encoding='utf-8');print(json.dumps(result,indent=2))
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
