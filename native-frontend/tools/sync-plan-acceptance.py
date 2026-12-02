"""Actual shared live grid edits and musical recovery; silent isolated relay."""
import argparse,array,base64,json,math,os,pathlib,shutil,struct,subprocess,tempfile,time,wave
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);p.add_argument('--policy',required=True,type=pathlib.Path);a=p.parse_args();exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);root=pathlib.Path(__file__).resolve().parents[2]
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
 url=json.loads(service.stdout.readline())['url'];launch('a','host',duration=25000);launch('b','join',state('a')['room'],duration=25000);wait(lambda:state('b')['clockSynced'] and state('a')['compatiblePeers']==1)
 for i,bpm in enumerate((120.,126.)):
  command('a',dict(t='load',deck=i,source=str(source),preparation={**prepared,'bpm':bpm}));wait(lambda:all(report(n)['decks'][i]['ready'] for n in clients));command('a',dict(t='seek',deck=i,position=5.+i*.13));command('a',dict(t='play',deck=i));wait(lambda:all(report(n)['decks'][i]['nativePlaying'] for n in clients))
 time.sleep(.4);r=report('a');now=r['session']['sessionNow'];horizon=800.;ds=[]
 for d in r['decks']:
  tr=d['transportAtNow'] or dict(at=now,pos=0.,rate=1.)
  ds.append(dict(loaded=d['ready'],playing=d['playing'],sync=False,vinyl=False,bpm=d['gridBpm'],origin=d['gridOrigin'],rate=d['rate'],position=line(d,now) if d['ready'] else 0.,horizonPosition=line(d,now+horizon) if d['ready'] else 0.,anchorSession=tr['at'],anchorPosition=tr['pos'],held=False,heldLocal=False,heldTransport=False,heldRate=1.))
 fixture=[dict(now=now,horizon=horizon,launchAt=now+35.,master=0,deck=1,op='align',decks=ds)];(out/'policy-input.json').write_text(json.dumps(fixture));subprocess.run([str(a.policy.resolve()),'--sync-fixture',str(out/'policy-input.json'),str(out/'policy-output.json')],check=True,timeout=5);plan=json.loads((out/'policy-output.json').read_text())[0];assert len(plan)==2 and plan[0]['seamless'] and plan[1]['seamless'];assert abs(plan[0]['rate']-plan[1]['rate'])>.001
 evidence['before']={n:report(n) for n in clients};evidence['plan']=plan
 command('a',{'t':'sync-plan','deck':1,'plan':plan})
 wait(lambda:all(len([f for f in state(n)['deckFacts'] if f.get('slide',0)>0])==2 for n in clients));evidence['queued']={n:report(n) for n in clients}
 wait(lambda:all(report(n)['decks'][1]['transportAtNow']['at']==plan[0]['at'] and abs(report(n)['decks'][1]['rate']-plan[0]['rate'])<1e-8 for n in clients));evidence['during']={n:report(n) for n in clients};assert all(abs(v['decks'][1]['rate']-plan[0]['rate'])<1e-8 for v in evidence['during'].values())
 wait(lambda:all(report(n)['decks'][1]['transportAtNow']['at']==plan[1]['at'] for n in clients));time.sleep(.35)
 rows=[];until=time.monotonic()+1.2
 while time.monotonic()<until:
  row={n:phase_error(report(n)) for n in clients};rows.append(row);time.sleep(.025)
 assert max(max(r.values()) for r in rows)<.012,rows
 evidence['after']={n:report(n) for n in clients};evidence['phaseErrorsBeats']=rows
 for proc in clients.values():assert proc.wait(timeout=30)==0
 for n in clients:
  r=report(n);assert not r['errors'] and r['mainsPeak']==0 and r['nativeServoDropped']==r['nativeAnchorDropped']==0
 result=dict(status='PASS',maximumNativeBeatPhaseError=max(max(r.values()) for r in rows),plan=plan,scope='Actual two native apps/engines; atomic shared policy plan through existing transport scheduler; isolated same-PC relay, muted mains',nativeSYNCButtonImplemented=False,WANTested=False)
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
