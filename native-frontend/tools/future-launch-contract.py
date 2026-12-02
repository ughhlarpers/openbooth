"""Actual scheduled programme launch, including long musical boundaries; muted mains."""
import argparse,array,base64,json,math,os,pathlib,shutil,struct,subprocess,tempfile,time,wave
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
 config=out/(n+'.config.json');config.write_text(json.dumps({'service':url,'mode':mode,'code':code,'peer':n*4,'name':n,'durationMs':duration,'sharedTracks':True}),encoding='utf-8');commands[n]=[];clients[n]=subprocess.Popen([str(exe),'--shared-mixer-probe',str(config),str(out/(n+'.json'))],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(n+'-profile'))},creationflags=subprocess.CREATE_NO_WINDOW);wait(lambda:report(n)['audioReady'] and report(n)['recording'] and state(n)['phase']=='joined')
def line(d,at):
 tr=d['transportAtNow'];return tr['pos']+(max(0,at-tr['at'])/1000*tr['rate'] if tr['playing'] else 0.)
def phase_error(report):
 ds=report['decks'];now=report['session']['sessionNow'];points=[]
 for d in ds[:2]:
  at=now+(d['rawHostNs']-report['nativeNowNs'])/1e6;points.append((d['rawPosition']+(now-at)/1000*d['rate']-d['gridOrigin'])*d['gridBpm']/60)
 return abs((points[0]-points[1]+.5)%1-.5)
try:
 url=json.loads(service.stdout.readline())['url'];launch('a','host',duration=a.lead_ms+12500);launch('b','join',state('a')['room'],duration=a.lead_ms+12500);wait(lambda:state('b')['clockSynced'] and state('a')['compatiblePeers']==1)
 command('a',dict(t='load',deck=1,source=str(source),preparation=prepared));wait(lambda:all(report(n)['decks'][1]['ready'] for n in clients));command('a',dict(t='seek',deck=1,position=12.));wait(lambda:all(report(n)['decks'][1]['transportAtNow'] and abs(report(n)['decks'][1]['transportAtNow']['pos']-12)<1e-6 for n in clients))
 for i in range(4):command('a',dict(t='ui-control',path='ch'+str(i)+'.fader',value=.65 if i==1 else 0.))
 time.sleep(.3)
 # Rejected local proposals must not enter the journal or be sent to a peer.
 before={n:state(n)['deckFacts'] for n in clients};invalidAt=state('a')['sessionNow']+180000
 landing=dict(pos=12.,rate=1.,playing=True,launch=False,seamless=False,ramp=False)
 command('a',dict(t='scheduled-transport',deck=1,at=invalidAt,**landing))
 command('a',dict(t='sync-plan',deck=1,plan=[dict(deck=1,at=invalidAt,slide=0,**landing)]))
 command('a',dict(t='loop-edit',deck=1,at=invalidAt,state=dict(active=True,hasLoop=True,start=12.,end=14.,beats=4.,pending=None),placement=landing))
 time.sleep(.3);assert all(state(n)['deckFacts']==before[n] for n in clients),'Over-limit proposal mutated the journal'
 evidence['overLimitNoMutation']={n:state(n)['deckFacts'] for n in clients}
 evidence['before']={n:report(n) for n in clients};at=state('a')['sessionNow']+a.lead_ms
 for n in clients:command(n,dict(t='begin-capture'))
 event=dict(deck=1,at=at,pos=12.,rate=1.,playing=True,launch=False,seamless=False,ramp=False,slide=0)
 if a.loop:command('a',dict(t='loop-edit',deck=1,at=at,state=dict(active=True,hasLoop=True,start=12.,end=14.,beats=4.,pending=None),placement=landing))
 else:command('a',dict(t='sync-plan',deck=1,plan=[event]))
 kind='deck-loop' if a.loop else 'deck-transport'
 wait(lambda:all(any(f['t']==kind and abs(f['at']-at)<.001 for f in state(n)['deckFacts']) for n in clients))
 evidence['acceptedFutureFact']={n:state(n)['deckFacts'] for n in clients}
 wait(lambda:state('a')['sessionNow']>at-1100,seconds=a.lead_ms/1000+5)
 for n in clients:command(n,dict(t='finish-capture'))
 wait(lambda:all(report(n)['capturedAudio'] and report(n)['capturedAudio']['frames']>10000 for n in clients));evidence['early']={n:report(n) for n in clients};assert all(state(n)['sessionNow']<at-600 for n in clients),'Early capture report exceeded its predeadline margin'
 assert all(report(n)['capturedAudio']['rms']==0 for n in clients)
 assert all(not evidence['early'][n]['decks'][1]['playing'] and abs(evidence['early'][n]['decks'][1]['uiPosition']-12)<1e-4 for n in clients),'Paused display moved before the scheduled launch'
 wait(lambda:state('a')['sessionNow']>at+300)
 for n in clients:command(n,dict(t='begin-capture'))
 time.sleep(.6)
 previous={n:report(n)['capturedAudio'] for n in clients}
 for n in clients:command(n,dict(t='finish-capture'))
 wait(lambda:all(report(n)['capturedAudio']!=previous[n] and report(n)['capturedAudio']['frames']>10000 for n in clients));evidence['after']={n:report(n) for n in clients};assert all(report(n)['capturedAudio']['rms']>1e-4 for n in clients)
 if a.loop:assert all(report(n)['decks'][1]['loop']['active'] and report(n)['decks'][1]['loop']['start']==12 and report(n)['decks'][1]['loop']['end']==14 for n in clients)
 result=dict(status='PASS',requestedLeadMs=a.lead_ms,compositeLoop=a.loop,targetSessionMs=at,earlyProgramme={n:evidence['early'][n]['capturedAudio'] for n in clients},laterProgramme={n:report(n)['capturedAudio'] for n in clients},earlyNativeStatus={n:evidence['early'][n]['decks'][1]['nativePlaying'] for n in clients},logicalPlaying={n:evidence['early'][n]['decks'][1]['playing'] for n in clients},scope='Only follower deck audible in programme tap; mains hold=0/mainOut=0; isolated two native apps; status is anticipatory; sampled predeadline programme interval is silent')

 for proc in clients.values():assert proc.wait(timeout=20)==0
 (out/'events.json').write_text(json.dumps(evidence,indent=2));(out/'result.json').write_text(json.dumps(result,indent=2));print(json.dumps(result,indent=2))
except Exception as e:
 (out/'events.json').write_text(json.dumps(evidence,indent=2));(out/'result.json').write_text(json.dumps(dict(status='FAIL',error=str(e)),indent=2));raise

finally:
 for proc in clients.values():
  if proc.poll() is None:proc.kill();proc.wait(timeout=5)
 for n in clients:
  try:
   folder=pathlib.Path(report(n)['temporaryDirectory'])
   if folder.is_dir() and not folder.is_symlink() and folder.name.startswith('SyzygyNative-') and folder.resolve().parent==pathlib.Path(tempfile.gettempdir()).resolve():shutil.rmtree(folder)
  except (OSError,ValueError,KeyError):pass
 if service.poll() is None:service.stdin.close();service.wait(timeout=5)
