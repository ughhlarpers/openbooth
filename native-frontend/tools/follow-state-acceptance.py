"""Real native session processes; automatic follow routing without opening devices."""
import argparse,json,os,pathlib,subprocess,time
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);args=p.parse_args()
exe=args.exe.resolve();out=args.out.resolve();out.mkdir(parents=True,exist_ok=False);root=pathlib.Path(__file__).resolve().parents[2]
clients={};commands={};evidence={}
service=subprocess.Popen([str(exe.parent/'node.exe'),str(root/'native-frontend/tools/room-test-service.mjs')],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=(out/'service.log').open('w'),creationflags=subprocess.CREATE_NO_WINDOW)
def report(n):
 end=time.monotonic()+2
 while True:
  try:return json.loads((out/(n+'.json')).read_text(encoding='utf-8'))
  except (OSError,ValueError):
   if time.monotonic()>end:raise
   time.sleep(.005)
def state(n):return report(n)['session']
def deck(n,i=1):return report(n)['decks'][i]
def wait(test,seconds=8):
 end=time.monotonic()+seconds
 while time.monotonic()<end:
  try:
   if test():return
  except (OSError,ValueError,KeyError,TypeError):pass
  time.sleep(.02)
 raise AssertionError('Timed out')
def cmd(n,c):
 commands[n].append(dict(id=len(commands[n])+1,command=c));tmp=out/(n+'.tmp');tmp.write_text(json.dumps(commands[n]));end=time.monotonic()+2
 while True:
  try:os.replace(tmp,out/(n+'.commands.json'));return
  except PermissionError:
   if time.monotonic()>end:raise
   time.sleep(.005)
def launch(n,mode,code=None):
 config=out/(n+'.config.json');config.write_text(json.dumps(dict(service=url,mode=mode,code=code,name=n,peer=n*4,durationMs=60000)));commands[n]=[]
 clients[n]=subprocess.Popen([str(exe),'--shared-deck-state-probe',str(config),str(out/(n+'.json'))],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(n+'-profile'))},creationflags=subprocess.CREATE_NO_WINDOW);wait(lambda:state(n)['phase']=='joined')
def transport(n,i,pos,rate,playing,at=None):cmd(n,dict(t='transport',deck=i,pos=pos,rate=rate,playing=playing,launch=False,seamless=False,ramp=False,**({'at':at} if at is not None else {})))
def change(n,rate,old):
 transport(n,0,10.,rate,True);wait(lambda:all(abs(deck(x,0)['transportAtNow']['rate']-rate)<1e-9 for x in clients if clients[x].poll() is None))
 cmd(n,dict(t='follow-tempo',deck=0,at=deck(n,0)['transportAtNow']['at'],**{'from':old,'to':rate}))
def capture(label):evidence[label]={n:report(n) for n in clients if clients[n].poll() is None}
try:
 url=json.loads(service.stdout.readline())['url'];launch('a','host');code=state('a')['room'];launch('b','join',code);wait(lambda:state('b')['clockSynced'] and state('a')['compatiblePeers']==1)
 for i in (0,1):cmd('a',dict(t='load',deck=i,identity=str(i+1)*64,duration=90));wait(lambda:deck('b',i)['load'] is not None)
 transport('a',0,10.,1.,True);transport('b',1,12.,1.,False);wait(lambda:deck('a')['transportAtNow'] is not None)
 cmd('b',dict(t='sync-enable',deck=1,on=True));wait(lambda:all(abs(deck(n)['transport']['rate']-120/126)<1e-8 for n in ('a','b')));capture('enableStopped')
 transport('b',1,12.,120/126,True);change('a',1.1,1.)
 wait(lambda:all(abs(deck(n)['transport']['rate']-132/126)<1e-8 for n in ('a','b')));capture('runningFollow')
 # B owns a future transport; A changes the leader. Only B carries that intent.
 at=state('b')['sessionNow']+2200;transport('b',1,20.,132/126,True,at);wait(lambda:deck('a')['transport']['at']==at);old=deck('b')['transport'];change('a',1.25,1.1)
 wait(lambda:all(deck(n)['transport']['peer']=='bbbb' and deck(n)['transport']['seq']>old['seq'] and deck(n)['transport']['at']<at-100 and abs(deck(n)['transport']['rate']-150/126)<1e-8 for n in ('a','b')));capture('foreignPendingOwner');wait(lambda:state('a')['sessionNow']>at+50)
 # A pending phase-correction pair is rebuilt by its owner, retiring its old tail.
 at=state('b')['sessionNow']+1600;first=dict(deck=1,at=at,pos=22.,rate=150/126*1.02,playing=True,launch=False,seamless=True,ramp=False,slide=1);last={**first,'at':at+400,'pos':22.+first['rate']*.4,'rate':150/126,'slide':2}
 cmd('b',dict(t='sync-plan',deck=1,plan=[first,last]));wait(lambda:any(f['deck']==1 and f['at']==at+400 for f in state('a')['deckFacts']));old=deck('b')['transport'];change('a',1.15,1.25)
 wait(lambda:all(deck(n)['transport']['peer']=='bbbb' and deck(n)['transport']['seq']>old['seq'] and abs(deck(n)['transport']['rate']-138/126)<1e-8 for n in ('a','b')));assert all(not any(f['deck']==1 and f['at']==at+400 for f in state(n)['deckFacts']) for n in ('a','b'));capture('correctionRebuilt');wait(lambda:state('b')['sessionNow']>deck('b')['transport']['at']+40)
 # A loop is not retimed. Its owner waits through the original deadline +30ms.
 at=state('b')['sessionNow']+1400;cmd('b',dict(t='loop-edit',deck=1,at=at,state=dict(active=True,hasLoop=True,start=2.,end=4.,beats=4.,pending=None)));wait(lambda:any(f['t']=='deck-loop' and f['at']==at for f in state('a')['deckFacts']));before=state('b')['followApplied'];change('a',1.25,1.15)
 wait(lambda:state('b')['followTimer']);assert state('b')['followApplied']==before and state('b')['sessionNow']<at;capture('loopDeferred')
 cmd('b',dict(t='reconnect'));wait(lambda:state('b')['phase']=='reconnecting');assert not state('b')['followTimer'];capture('pendingReconnectTimerStopped');wait(lambda:state('b')['phase']=='joined' and state('b')['clockSynced'])
 wait(lambda:state('b')['followApplied']>before);assert deck('b')['transport']['at']>=at+30;capture('loopCompleted');wait(lambda:state('b')['sessionNow']>deck('b')['transport']['at']+40)
 # A later SYNC-off fact prevents retained requests reapplying.
 cmd('b',dict(t='sync-enable',deck=1,on=False));wait(lambda:any(f['path']=='deck1.syncOn' and f['value']==0 for f in state('a')['controls']));before=deck('b')['transport'];change('a',1.,1.25);time.sleep(.3);assert deck('b')['transport']==before;capture('syncOff')
 cmd('b',dict(t='sync-enable',deck=1,on=True));wait(lambda:abs(deck('b')['transport']['rate']-120/126)<1e-8);wait(lambda:state('b')['sessionNow']>deck('b')['transport']['at']+50)
 # Recovery must not continuously republish an already fulfilled request.
 change('a',1.2,1.);wait(lambda:abs(deck('b')['transport']['rate']-144/126)<1e-8);settled={n:state(n)['nextAuthorSequence'] for n in ('a','b')};time.sleep(.4);assert all(state(n)['nextAuthorSequence']==settled[n] and not state(n)['followTimer'] for n in ('a','b'));capture('idleQuiescence')
 cmd('b',dict(t='reconnect'));wait(lambda:state('b')['phase']=='reconnecting');wait(lambda:state('b')['phase']=='joined' and state('b')['clockSynced']);wait(lambda:abs(deck('b')['transport']['rate']-144/126)<1e-8);capture('reconnect')
 # Successor snapshots retain requests and their sequence guards.
 # A departs while owning a pending loop. B inherits authority and fulfils
 # the request after its guarded deadline, without retiming the old loop.
 at=state('a')['sessionNow']+2400;cmd('a',dict(t='loop-edit',deck=1,at=at,state=dict(active=True,hasLoop=True,start=4.,end=6.,beats=4.,pending=None)));wait(lambda:any(f['t']=='deck-loop' and f['at']==at for f in state('b')['deckFacts']));before=state('b')['followApplied'];change('b',1.1,1.2);wait(lambda:state('a')['followTimer']);
 cmd('a',dict(t='handoff',peer='bbbb'));wait(lambda:state('b')['authority']=='bbbb');cmd('a',dict(t='finish'));assert clients['a'].wait(timeout=5)==0;wait(lambda:state('b')['peers']==0);wait(lambda:state('b')['followApplied']>before);assert deck('b')['transport']['at']>=at+30;capture('departedPendingOwner');wait(lambda:state('b')['sessionNow']>deck('b')['transport']['at']+40)
 saved=state('b')['followFacts'];launch('c','join',code);wait(lambda:state('c')['clockSynced'] and state('c')['followFacts']==saved);capture('successorSnapshot')
 for n in ('b','c'):cmd(n,dict(t='finish'));assert clients[n].wait(timeout=5)==0
 for n in clients:assert not report(n)['errors'] and not report(n)['audioDeviceOpened'] and not report(n)['midiDeviceOpened'],report(n)
 result=dict(status='PASS',scope='Actual native session processes, isolated same-PC application relay, no audio/MIDI devices opened',checks=list(evidence),automaticRouting=True,WANTested=False)
 (out/'result.json').write_text(json.dumps(result,indent=2));print(json.dumps(result,indent=2))
except Exception as e:
 (out/'result.json').write_text(json.dumps(dict(status='FAIL',error=str(e)),indent=2));raise
finally:
 (out/'events.json').write_text(json.dumps(evidence,indent=2))
 for proc in clients.values():
  if proc.poll() is None:proc.kill();proc.wait(timeout=5)
 if service.poll() is None:service.stdin.close();service.wait(timeout=5)
