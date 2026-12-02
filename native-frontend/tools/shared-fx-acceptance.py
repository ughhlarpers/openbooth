"""Actual shared native Beat FX controls, audio and recovery; silent isolated relay."""
import argparse,array,base64,json,math,os,pathlib,shutil,struct,subprocess,tempfile,time,wave
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);a=p.parse_args();exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);root=pathlib.Path(__file__).resolve().parents[2]
source=out/'jog-track.wav';samples=array.array('h')
for i in range(24000*90):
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
 raise AssertionError('Timed out waiting for shared FX')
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
def fx(n):return report(n)['fxControls']
def setfx(n,path,value,names=('a','b')):
 command(n,{'t':'fx-control','path':path,'value':value});wait(lambda:all(abs(fx(p)[path]-value)<1e-8 for p in names))
def equal(names=('a','b')):return all(fx(n)==fx(names[0]) for n in names)
def audio(label,names=('a','b')):
 for n in names:command(n,{'t':'begin-capture'})
 time.sleep(.85)
 for n in names:command(n,{'t':'finish-capture'})
 time.sleep(.25);rows={n:report(n)['capturedAudio'] for n in names};assert all(x and x['frames']>24000 and x['finite'] and x['acRms']>1e-5 for x in rows.values()),rows;evidence[label]=rows;return rows

def dryRecovery(label,names=('a','b')):
 rows=[]
 for attempt in range(8):
  sample=audio(label+'-'+str(attempt),names);rows.append(sample)
  if all(.8<sample[n]['rms']/dry['b']['rms']<1.2 for n in names):evidence[label]=rows;return sample
 raise AssertionError((label,'FX tail did not return to dry',rows))
def phase(label,names=('a','b')):
 rows={n:report(n)['fxGrid'] for n in names};at=max(x['sessionAt'] for x in rows.values());beats=[x['phase']+(at-x['sessionAt'])*x['bps']/1000 for x in rows.values()];difference=max(beats)-min(beats);assert all(abs(x['bps']-fx(n)['fx.bpm']/60)<1e-8 for n,x in rows.items());assert difference<.005,(label,rows,difference);evidence[label]={'grids':rows,'differenceBeats':difference}
try:
 url=json.loads(service.stdout.readline())['url'];launch('a','host');launch('b','join',state('a')['room']);wait(lambda:state('b')['clockSynced'] and state('a')['compatiblePeers']==1 and equal())
 command('a',{'t':'load','deck':0,'source':str(source),'preparation':prepared});wait(lambda:all(d(n)['ready'] for n in clients));command('a',{'t':'play','deck':0});wait(lambda:all(d(n)['nativePlaying'] for n in clients));time.sleep(.6);dry=audio('dry');capture('baselineAlignment')
 # Exercise all selectors through the real FX changed callback without rendering them all as an audio-quality claim.
 for value in range(17):setfx('a','fx.select',value)
 for path,value in [('fx.beats',.75),('fx.time',.61),('fx.depth',.73),('fx.freqHi',0),('fx.freqMid',0),('fx.freqLow',0),('fx.bpm',132.5),('fx.source',2),('fx.automatic',0)]:setfx('b',path,value)
 phase('manualPhase');assert all(abs(fx(n)['fx.bpm']-132.5)<1e-8 for n in clients)
 command('a',{'t':'fx-assign','index':0,'on':True});wait(lambda:all(fx(n)['fx.assign']==1 for n in clients));command('b',{'t':'fx-assign','index':2,'on':True});wait(lambda:all(fx(n)['fx.assign']==5 for n in clients));command('a',{'t':'fx-assign','index':4,'on':True});wait(lambda:all(fx(n)['fx.assign']==16 for n in clients));evidence['allControls']={n:report(n) for n in clients}
 setfx('a','fx.automatic',1);setfx('b','fx.depth',.67);assert all(fx(n)['fx.bpm']==132.5 for n in clients);setfx('b','fx.automatic',0);phase('restoredManualPhase')
 at=state('a')['sessionNow'];command('a',{'t':'control','path':'fx.depth','value':.2,'at':at});command('b',{'t':'control','path':'fx.depth','value':.8,'at':at});wait(lambda:all(fx(n)['fx.depth']==.8 for n in clients));evidence['contention']={n:report(n) for n in clients}
 for path,value in [('fx.select',1),('fx.beats',1),('fx.time',.5),('fx.depth',.7),('fx.freqHi',1),('fx.freqMid',1),('fx.freqLow',1),('fx.source',0),('fx.bpm',120),('fx.on',1)]:setfx('a',path,value)
 time.sleep(1.5);wet=audio('echo');assert all(wet[n]['rms']>dry[n]['rms']*1.2 for n in clients),(dry,wet);capture('wetAlignment');command('b',{'t':'fx-assign','index':0,'on':True});wait(lambda:all(fx(n)['fx.assign']==1 for n in clients));time.sleep(1.5);channel=audio('channelEcho');assert all(channel[n]['rms']>dry[n]['rms']*1.2 for n in clients),(dry,channel);command('a',{'t':'fx-assign','index':4,'on':True});wait(lambda:all(fx(n)['fx.assign']==16 for n in clients));setfx('b','fx.on',0);time.sleep(.6);off=dryRecovery('off')
 command('b',{'t':'reconnect'});wait(lambda:state('b')['phase']=='reconnecting');setfx('a','fx.bpm',126.2,('a',));setfx('a','fx.on',1,('a',));wait(lambda:state('b')['phase']=='joined' and state('b')['clockSynced'] and equal());phase('reconnectPhase');evidence['reconnect']={n:report(n) for n in clients};setfx('a','fx.bpm',120)
 command('b',{'t':'restart-audio'});wait(lambda:not report('b')['audioReady']);wait(lambda:report('b')['audioReady'] and d('b')['ready'] and d('b')['nativePlaying']);time.sleep(1.8);assert equal();phase('coldPhase');cold=audio('coldAudio');assert all(cold[n]['rms']>dry[n]['rms']*1.2 for n in clients),cold
 command('a',{'t':'disconnect'});wait(lambda:state('b')['authority']=='bbbb');launch('c','join',state('b')['room'],20000);wait(lambda:d('c')['ready'] and d('c')['nativePlaying'] and equal(('b','c')));time.sleep(1.8);phase('newPeerPhase',('b','c'));new=audio('newPeerAudio',('b','c'));assert all(x['rms']>dry['b']['rms']*1.2 for x in new.values()),new;capture('newPeerAlignment',.6,True,('b','c'));setfx('c','fx.on',0,('b','c'));time.sleep(.7);final=dryRecovery('successorOff',('b','c'));evidence['final']={n:report(n) for n in clients}
 (out/'events.json').write_text(json.dumps(evidence,indent=2))
 for proc in clients.values():assert proc.wait(timeout=65)==0
 recordings={}
 for n in clients:
  r=report(n);assert r['status']=='CAPTURED' and not r['errors'] and r['mainsPeak']==0 and r['nativeServoDropped']==r['nativeAnchorDropped']==0,r
  raw=(out/(n+'.wav')).read_bytes();at=12;chunks={}
  while at+8<=len(raw):key,size=struct.unpack_from('<4sI',raw,at);chunks[key]=raw[at+8:at+8+size];at+=8+size+(size&1)
  values=array.array('f');values.frombytes(chunks[b'data']);assert values and all(math.isfinite(v) for v in values);rms=math.sqrt(sum(v*v for v in values)/len(values));assert rms>1e-4 and r['recordingReport']['droppedFrames']==0;recordings[n]={'frames':len(values)//2,'rms':rms}
 result={'status':'PASS','recordings':recordings,'echoRMSRatio':{n:wet[n]['rms']/dry[n]['rms'] for n in ('a','b')},'offRMSRatio':{n:off[n]['rms']/dry[n]['rms'] for n in ('a','b')},'channelEchoRMSRatio':{n:channel[n]['rms']/dry[n]['rms'] for n in ('a','b')},'maximumManualGridDifferenceBeats':max(evidence[k]['differenceBeats'] for k in ['manualPhase','restoredManualPhase','reconnectPhase','coldPhase','newPeerPhase']),'maximumSteadyNativeDifferenceMs':max(x['differenceMs'] for k in ['baselineAlignment','wetAlignment','newPeerAlignment'] for x in evidence[k] if x['eligible']),'scope':'Actual native apps/audio; isolated same-PC application relay; hold=0/mainOut=0','WANTested':False,'physicalListeningMIDI':False,'FXDelayBuffersTransferred':False};(out/'result.json').write_text(json.dumps(result,indent=2));print(json.dumps(result,indent=2))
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
