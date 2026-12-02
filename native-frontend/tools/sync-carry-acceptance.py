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
def projection(r,at,horizon=600.):
 ds=[]
 for i,d in enumerate(r['decks']):
  tr=d['transportAtNow'] or dict(at=at,pos=0.,rate=1.,loadPeer='',loadSeq=0)
  ds.append(dict(loaded=d['ready'],playing=d['playing'],sync=i==1,vinyl=False,bpm=d['gridBpm'],origin=d['gridOrigin'],rate=d['rate'],position=line(d,at) if d['ready'] else 0.,horizonPosition=line(d,at+horizon) if d['ready'] else 0.,anchorSession=tr['at'],anchorPosition=tr['pos'],held=i==1,heldLocal=True,heldTransport=True,heldRate=tr['rate'],loadKey=str(tr.get('loadPeer',''))+':'+str(tr.get('loadSeq',0))))
 return ds
counter=0
def calculate(c):
 global counter
 counter+=1;src=out/('policy-'+str(counter)+'.json');dst=out/('plan-'+str(counter)+'.json');src.write_text(json.dumps([c]));subprocess.run([str(a.policy.resolve()),'--sync-fixture',str(src),str(dst)],check=True,timeout=5);return json.loads(dst.read_text())[0]
def pending(fact,transport=True):return dict(transport=transport,peer=fact['peer'],loadKey=fact['loadPeer']+':'+str(fact['loadSeq']),seq=fact['seq'],at=fact['at'],pos=fact.get('pos',0.),rate=fact.get('rate',1.),playing=fact.get('playing',True),launch=fact.get('launch',False),seamless=fact.get('seamless',False),ramp=fact.get('ramp',False),slide=fact.get('slide',0))
def sample_phase(label):
 rows=[]
 for _ in range(15):rows.append({n:phase_error(report(n)) for n in clients});time.sleep(.025)
 assert max(max(v.values()) for v in rows)<.015,rows;evidence[label]=dict(reports={n:report(n) for n in clients},errors=rows)
try:
 url=json.loads(service.stdout.readline())['url'];launch('a','host',duration=45000);launch('b','join',state('a')['room'],duration=45000);wait(lambda:state('b')['clockSynced'] and state('a')['compatiblePeers']==1)
 for i,bpm in enumerate((120.,126.)):
  command('a',dict(t='load',deck=i,source=str(source),preparation={**prepared,'bpm':bpm}));wait(lambda:all(report(n)['decks'][i]['ready'] for n in clients));command('a',dict(t='seek',deck=i,position=5.+i*.13))
 for i in range(4):command('a',dict(t='ui-control',path='ch'+str(i)+'.fader',value=.65 if i==1 else 0.))
 command('a',dict(t='play',deck=0));wait(lambda:all(report(n)['decks'][0]['nativePlaying'] for n in clients))
 at=state('a')['sessionNow']+2200;event=dict(deck=1,at=at,pos=5.13,rate=1.,playing=True,launch=False,seamless=False,ramp=False,slide=0);command('a',dict(t='sync-plan',deck=1,plan=[event]));wait(lambda:any(f['deck']==1 and f.get('at')==at for f in state('b')['deckFacts']));old=next(f for f in state('a')['deckFacts'] if f['deck']==1 and f.get('at')==at)
 command('a',dict(t='rate',deck=0,value=1.25));wait(lambda:all(abs(report(n)['decks'][0]['rate']-1.25)<1e-8 for n in clients));r=report('a');now=r['session']['sessionNow'];change=dict(at=r['decks'][0]['transportAtNow']['at'],from_=1.,to=1.25);change['from']=change.pop('from_');c=dict(op='carry',now=now,horizon=600.,launchAt=now+30,deck=1,master=0,decks=projection(r,now),pending=pending(old),self='aaaa',wanted=120*1.25/126,change=change)
 moved=calculate(c);assert moved['kind']=='transport' and len(moved['events'])==1 and moved['events'][0]['at']<at-100;new_at=moved['events'][0]['at']
 for n in clients:command(n,dict(t='begin-capture'))
 command('a',dict(t='sync-plan',deck=1,plan=moved['events']));time.sleep(.5)
 for n in clients:command(n,dict(t='finish-capture'))
 wait(lambda:all(report(n)['capturedAudio'] and report(n)['capturedAudio']['frames']>10000 for n in clients));early={n:report(n) for n in clients};assert all(r['capturedAudio']['rms']==0 and r['session']['sessionNow']<new_at-100 for r in early.values())
 wait(lambda:state('a')['sessionNow']>new_at+50)
 for n in clients:command(n,dict(t='begin-capture'))
 time.sleep(.12)
 for n in clients:command(n,dict(t='finish-capture'))
 wait(lambda:all(report(n)['capturedAudio']['rms']>1e-4 for n in clients));assert all(state(n)['sessionNow']<at-25 for n in clients);evidence['retimedLaunch']=dict(original=old,carry=moved,early=early,reports={n:report(n) for n in clients});wait(lambda:state('a')['sessionNow']>at+100)

 r=report('a');now=r['session']['sessionNow'];initial=calculate(dict(op='align',now=now,horizon=1800.,launchAt=now+30,deck=1,master=0,decks=projection(r,now,1800.)));command('a',dict(t='sync-plan',deck=1,plan=initial));wait(lambda:any(f.get('slide')==2 and f['at']==initial[1]['at'] for f in state('b')['deckFacts']));old=next(f for f in state('a')['deckFacts'] if f.get('slide')==2 and f['at']==initial[1]['at']);command('a',dict(t='rate',deck=0,value=1.1));wait(lambda:abs(report('a')['decks'][0]['rate']-1.1)<1e-8);r=report('a');now=r['session']['sessionNow'];c=dict(op='carry',now=now,horizon=600.,launchAt=now+30,deck=1,master=0,decks=projection(r,now),pending=pending(old),self='aaaa',wanted=120*1.1/126,change=dict(at=r['decks'][0]['transportAtNow']['at'],to=1.1));c['change']['from']=1.25;rebuilt=calculate(c);assert rebuilt['kind']=='realign' and len(rebuilt['events'])==2 and rebuilt['events'][0]['at']<initial[0]['at'];command('a',dict(t='sync-plan',deck=1,plan=rebuilt['events']));wait(lambda:all(report(n)['decks'][1]['transportAtNow']['at']==rebuilt['events'][1]['at'] for n in clients));wait(lambda:state('a')['sessionNow']>max(initial[1]['at'],rebuilt['events'][1]['at'])+350);sample_phase('rebuiltCorrection');assert all(not any(f.get('seq')==old['seq'] and f['peer']==old['peer'] for f in state(n)['deckFacts']) for n in clients)
 at=state('a')['sessionNow']+1400;loop=dict(active=True,hasLoop=True,start=4.,end=4.+4*60/126,beats=4.,pending=None);placement=dict(pos=4.,rate=120*1.1/126,playing=True,launch=False,seamless=False,ramp=False);command('a',dict(t='loop-edit',deck=1,state=loop,placement=placement,at=at));wait(lambda:any(f['t']=='deck-loop' and f['deck']==1 and f['at']==at for f in state('b')['deckFacts']));old=next(f for f in state('a')['deckFacts'] if f['t']=='deck-loop' and f['deck']==1 and f['at']==at);command('a',dict(t='rate',deck=0,value=1.2));wait(lambda:abs(report('a')['decks'][0]['rate']-1.2)<1e-8);r=report('a');now=r['session']['sessionNow'];c=dict(op='carry',now=now,horizon=600.,launchAt=now+30,deck=1,master=0,decks=projection(r,now),pending=pending(old,False),self='aaaa',wanted=120*1.2/126,change=dict(at=r['decks'][0]['transportAtNow']['at'],to=1.2));c['change']['from']=1.1;deferred=calculate(c);assert deferred['kind']=='deferred' and not deferred['events'] and abs(deferred['dueAt']-at-30)<1e-6;wait(lambda:state('a')['sessionNow']>deferred['dueAt']+100);r=report('a');now=r['session']['sessionNow'];last=r['decks'][1]['transportAtNow'];c.update(op='carry-finish',decks=projection(r,now),callbackAt=now,callbackSync=True,callbackPlaying=r['decks'][1]['playing'],callbackPeer=last['peer'],callbackSeq=last['seq'],callbackLoadKey=last['loadPeer']+':'+str(last['loadSeq']));stale={**c,'callbackSeq':last['seq']+1};assert not calculate(stale)['events'];finished=calculate(c);assert len(finished['events'])==2;command('a',dict(t='sync-plan',deck=1,plan=finished['events']));wait(lambda:all(report(n)['decks'][1]['transportAtNow']['at']==finished['events'][1]['at'] for n in clients));time.sleep(.4);sample_phase('deferredLoop');evidence['deferred']=dict(pending=old,carry=deferred,finish=finished)
 for proc in clients.values():assert proc.wait(timeout=50)==0
 for n in clients:
  r=report(n);assert not r['errors'] and r['mainsPeak']==0 and r['nativeServoDropped']==r['nativeAnchorDropped']==0
 result=dict(status='PASS',scope='Actual two native apps/engines; calculated carry results submitted through existing shared transport/loop scheduler; isolated same-PC relay, muted mains',checks=['future launch retimed earlier without early start','pending correction rebuilt and obsolete tail retired','loop carry waits until original action plus 30ms','stale callback guard suppresses alignment','matching callback aligns through active loop'],automaticFollowBound=False,WANTested=False,maximumNativeBeatPhaseError=max(max(v.values()) for label in ['rebuiltCorrection','deferredLoop'] for v in evidence[label]['errors']))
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
