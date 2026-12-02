"""Automatic tempo follow from actual tempo widgets; silent isolated native engines."""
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
def capture(label):evidence[label]={n:report(n) for n in clients}
def sample(label,limit=.02):
 time.sleep(.45);rows=[]
 for _ in range(12):rows.append({n:phase_error(report(n)) for n in clients});time.sleep(.025)
 evidence[label]=dict(reports={n:report(n) for n in clients},errors=rows)
 assert max(max(v.values()) for v in rows)<limit,rows
try:
 url=json.loads(service.stdout.readline())['url'];launch('a','host',duration=40000);launch('b','join',state('a')['room'],duration=40000);wait(lambda:state('b')['clockSynced'] and state('a')['compatiblePeers']==1)
 for i,bpm in enumerate((120.,126.)):
  command('a',dict(t='load',deck=i,source=str(source),preparation={**prepared,'bpm':bpm}));wait(lambda:all(report(n)['decks'][i]['ready'] for n in clients));command('a',dict(t='seek',deck=i,position=5.+i*.13))
 for i in range(4):command('a',dict(t='ui-control',path='ch'+str(i)+'.fader',value=.55 if i<2 else 0.))
 command('a',dict(t='play',deck=0));wait(lambda:all(report(n)['decks'][0]['nativePlaying'] for n in clients))
 command('b',dict(t='sync-enable',deck=1,on=True));wait(lambda:all(abs(report(n)['decks'][1]['rate']-120/126)<1e-8 for n in clients));capture('enableStopped')
 command('b',dict(t='play',deck=1));wait(lambda:all(report(n)['decks'][1]['nativePlaying'] for n in clients));sample('syncedStart')
 command('a',dict(t='rate',deck=0,value=1.1));wait(lambda:all(abs(report(n)['decks'][1]['rate']-132/126)<1e-8 for n in clients));capture('actualTempoWidget')
 # A tempo change preserves phase at the action time; remote arrival can have
 # a transient difference. Measure steady alignment separately, not bit equality.
 sample('steadyFollow',.04)
 # B owns a future launch; A's pitch widget must make B carry it automatically.
 command('b',dict(t='play',deck=1));wait(lambda:all(not report(n)['decks'][1]['playing'] for n in clients))
 at=state('b')['sessionNow']+2000;event=dict(deck=1,at=at,pos=12.,rate=132/126,playing=True,launch=True,seamless=False,ramp=False,slide=0)
 command('b',dict(t='sync-plan',deck=1,plan=[event]));wait(lambda:any(f['deck']==1 and f['at']==at for f in state('a')['deckFacts']));old=next(f for f in state('b')['deckFacts'] if f['deck']==1 and f['at']==at)
 command('a',dict(t='rate',deck=0,value=1.25));wait(lambda:all(any(f['deck']==1 and f['peer']=='bbbb' and f['seq']>old['seq'] and f['at']<at-100 and abs(f.get('rate',0)-150/126)<1e-8 for f in state(n)['deckFacts']) for n in clients));capture('foreignPendingOwner')
 wait(lambda:state('a')['sessionNow']>at+100)
 # Live enabling performs phase correction; this tests automatic scheduled
 # pair creation without supplying any calculated correction plan in the harness.
 command('b',dict(t='sync-enable',deck=1,on=True));wait(lambda:all(report(n)['decks'][1]['transportAtNow'].get('slide')==2 for n in clients));sample('automaticAlignment')
 for n in clients:command(n,dict(t='begin-capture'))
 time.sleep(.3)
 for n in clients:command(n,dict(t='finish-capture'))
 wait(lambda:all(report(n)['capturedAudio'] and report(n)['capturedAudio']['rms']>1e-4 for n in clients));capture('actualProgramme')
 command('b',dict(t='cursor',x=.5,y=.35,target='mx@djm-a9:ch0.eqHi',u=.5,v=.5,pressed=True));time.sleep(.25);command('a',dict(t='cursor-snapshot'));wait(lambda:(out/'a-cursor.png').exists());evidence['cursorImage']=str(out/'a-cursor.png')
 for proc in clients.values():assert proc.wait(timeout=50)==0
 for n in clients:
  r=report(n);assert not r['errors'] and r['mainsPeak']==0 and r['nativeServoDropped']==r['nativeAnchorDropped']==0,r['errors']
 result=dict(status='PASS',scope='Actual two native apps/engines; real play and tempo-widget callbacks trigger follow and pending-owner carry; isolated same-PC relay, muted hardware mains',checks=list(evidence),automaticFollowBound=True,WANTested=False,physicalListeningTested=False,maximumSettledNativeBeatPhaseError=max(max(v.values()) for label in ['syncedStart','steadyFollow','automaticAlignment'] for v in evidence[label]['errors']))
 (out/'result.json').write_text(json.dumps(result,indent=2));print(json.dumps(result,indent=2))
except Exception as e:
 (out/'result.json').write_text(json.dumps(dict(status='FAIL',error=str(e)),indent=2));raise
finally:
 (out/'events.json').write_text(json.dumps(evidence,indent=2))
 for proc in clients.values():
  if proc.poll() is None:proc.kill();proc.wait(timeout=5)
 for n in clients:
  try:
   folder=pathlib.Path(report(n)['temporaryDirectory'])
   if folder.is_dir() and not folder.is_symlink() and folder.name.startswith('SyzygyNative-') and folder.resolve().parent==pathlib.Path(tempfile.gettempdir()).resolve():shutil.rmtree(folder)
  except (OSError,ValueError,KeyError):pass
 if service.poll() is None:service.stdin.close();service.wait(timeout=5)
