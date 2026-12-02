"""Actual scheduled programme launch, including long musical boundaries; muted mains."""
import argparse,array,base64,hashlib,json,math,os,pathlib,shutil,struct,subprocess,tempfile,time,wave
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);p.add_argument('--loop',action='store_true');p.add_argument('--lead-ms',type=int,default=2500);a=p.parse_args();assert 2000<=a.lead_ms<=15000;exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);root=pathlib.Path(__file__).resolve().parents[2]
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
 raise AssertionError('Timed out waiting for shared audio-startup state')
def command(n,c):
 commands[n].append({'id':len(commands[n])+1,'command':c});p=out/(n+'.commands.json');tmp=p.with_suffix('.tmp');tmp.write_text(json.dumps(commands[n]),encoding='utf-8');end=time.monotonic()+2
 while True:
  try:os.replace(tmp,p);return
  except PermissionError:
   if time.monotonic()>end:raise
   time.sleep(.01)
def launch(n,mode,code=None,duration=None):
 if duration is None:duration=60000
 config=out/(n+'.config.json');config.write_text(json.dumps({'service':url,'mode':mode,'code':code,'peer':n*4,'name':n,'durationMs':duration,'sharedTracks':True,'deferAudio':n=='a'}),encoding='utf-8');commands[n]=[];clients[n]=subprocess.Popen([str(exe),'--shared-mixer-probe',str(config),str(out/(n+'.json'))],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(n+'-profile'))},creationflags=subprocess.CREATE_NO_WINDOW);wait(lambda:bool(report(n)['decks']) and state(n)['phase']=='joined' and (n=='a' or report(n)['audioReady'] and report(n)['recording']))
def line(d,at):
 tr=d['transportAtNow'];return tr['pos']+(max(0,at-tr['at'])/1000*tr['rate'] if tr['playing'] else 0.)
def phase_error(report):
 ds=report['decks'];now=report['session']['sessionNow'];points=[]
 for d in ds[:2]:
  at=now+(d['rawHostNs']-report['nativeNowNs'])/1e6;points.append((d['rawPosition']+(now-at)/1000*d['rate']-d['gridOrigin'])*d['gridBpm']/60)
 return abs((points[0]-points[1]+.5)%1-.5)

def transports(n):return [f for f in state(n)['deckFacts'] if f['t'] in ['deck-transport','deck-loop']]
def programme(label):
 old={n:report(n)['nativeNowNs'] for n in clients}
 for n in clients:command(n,dict(t='begin-capture'))
 time.sleep(.3)
 for n in clients:command(n,dict(t='finish-capture'))
 wait(lambda:all(report(n)['commandId']>=len(commands[n]) and report(n)['nativeNowNs']>old[n] and report(n).get('capturedAudio',{}).get('frames',0)>5000 for n in clients))
 evidence[label]={n:report(n)['capturedAudio'] for n in clients};assert all(v['finite'] and v['rms']>.02 for v in evidence[label].values()),evidence[label]
 # Project each native feedback sample to one session instant; do not compare
 # recording-buffer starts or treat device buffers as a latency measurement.
 time.sleep(.25);alignment=[]
 for _ in range(8):
  rs={n:report(n) for n in clients};at=max(r['session']['sessionNow'] for r in rs.values());positions={n:r['decks'][0]['position']+(at-r['decks'][0]['sessionAtPosition'])*r['decks'][0]['rate']/1000 for n,r in rs.items()};error=abs(positions['a']-positions['b']);alignment.append(dict(at=at,positions=positions,errorMs=error*1000));assert error<.03,(label,alignment[-1]);time.sleep(.025)
 evidence[label+'NativeAlignment']=alignment
try:
 url=json.loads(service.stdout.readline())['url'];launch('a','host',duration=25000);launch('b','join',state('a')['room'],duration=25000);wait(lambda:state('b')['clockSettled'] and state('a')['compatiblePeers']==1)
 command('a',dict(t='load',deck=0,source=str(source),preparation=prepared));identity=hashlib.sha256(source.read_bytes()).hexdigest();wait(lambda:all(report(n)['decks'][0]['identity']==identity for n in clients) and report('b')['decks'][0]['ready']);command('a',dict(t='ui-control',path='ch0.fader',value=.65));assert not report('a')['audioReady'];command('b',dict(t='play',deck=0));wait(lambda:report('b')['decks'][0]['playing']);before=transports('b');evidence['BeforeLocalListening']={n:report(n) for n in clients}
 command('a',dict(t='play',deck=0));wait(lambda:report('a')['audioReady'] and report('a')['decks'][0]['ready'] and report('a')['decks'][0]['nativePlaying']);assert transports('b')==before and transports('a')==before,'Opening a local output republished transport';programme('BothHaveProgrammeWithoutReset')
 command('a',dict(t='audio-stop'));wait(lambda:not report('a')['audioReady']);assert report('b')['decks'][0]['playing'];command('a',dict(t='play',deck=0));wait(lambda:report('a')['audioReady'] and report('a')['decks'][0]['ready'] and report('a')['decks'][0]['nativePlaying']);assert transports('a')==before and transports('b')==before;programme('ReopenFollowsExistingTimeline')
 command('a',dict(t='audio-stop'));wait(lambda:not report('a')['audioReady']);command('a',dict(t='play',deck=0));wait(lambda:report('a')['commandId']>=len(commands['a']) and report('a')['decks'][0]['startupPending']);evidence['OpeningBeforeRemotePause']=report('a');command('b',dict(t='play',deck=0));wait(lambda:report('b')['commandId']>=len(commands['b']) and report('a')['audioReady'] and not any(report(n)['decks'][0]['playing'] for n in clients));time.sleep(.3);assert not any(report(n)['decks'][0]['nativePlaying'] for n in clients);evidence['RemotePauseWinsDuringOpening']={n:report(n) for n in clients}
 for proc in clients.values():assert proc.wait(timeout=30)==0
 for n in clients:assert not report(n)['errors'] and report(n)['mainsPeak']==0 and report(n)['recordingReport']['droppedFrames']==0
 (out/'events.json').write_text(json.dumps(evidence,indent=2));(out/'result.json').write_text(json.dumps(dict(status='PASS',checks=list(evidence),scope='Two actual native Windows apps on a local relay with muted outputs; enabling/reopening one output preserves existing shared transport. No WAN or listening claim.'),indent=2))
except Exception as e:
 (out/'events.json').write_text(json.dumps(evidence,indent=2));(out/'result.json').write_text(json.dumps(dict(status='FAIL',error=str(e)),indent=2));raise
finally:
 for proc in clients.values():
  if proc.poll() is None:proc.kill();proc.wait(timeout=5)
 for n in clients:
  try:
   folder=pathlib.Path(report(n)['temporaryDirectory'])
   if folder.is_dir() and not folder.is_symlink() and folder.name.startswith('SyzygyNative-') and folder.resolve().parent==pathlib.Path(tempfile.gettempdir()).resolve():shutil.rmtree(folder)
  except (OSError,KeyError,ValueError):pass
 if service.poll() is None:service.stdin.close();service.wait(timeout=5)
