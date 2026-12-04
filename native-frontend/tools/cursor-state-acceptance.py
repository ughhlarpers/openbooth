"""Real native cursor presence; no audio/MIDI devices opened."""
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
   value=test()
   if value:return value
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
def cursor(n,peer):return next((c for c in report(n)['cursors'] if c['peer']==peer),{})
def fader(s):return next((row['value'] for row in s['controls'] if row['path']=='ch0.fader'),None)
try:
 url=json.loads(service.stdout.readline())['url'];launch('a','host');code=state('a')['room'];launch('b','join',code);wait(lambda:state('b')['clockSynced'] and state('a')['compatiblePeers']==1)
 sequence={n:state(n)['nextAuthorSequence'] for n in ('a','b')}
 cmd('a',dict(t='cursor',x=.2,y=.3,target='mx@djm-a9:ch0.eqHi',u=.5,v=.5,pressed=False));wait(lambda:cursor('b','aaaa')['visible']);capture('receiveHover')
 time.sleep(.06);cmd('a',dict(t='cursor',x=.3,y=.4,target='mx@djm-a9:ch0.eqHi',u=.7,v=.2,pressed=True));wait(lambda:cursor('b','aaaa')['pressed'] and cursor('b','aaaa')['x']==.3);capture('pressed')
 time.sleep(1.2);assert cursor('b','aaaa')['visible'] and cursor('b','aaaa')['x']==.3;assert all(state(n)['nextAuthorSequence']==sequence[n] and not state(n)['deckFacts'] and not state(n)['facts'] and not state(n)['followFacts'] for n in ('a','b'));capture('stationaryAndMusicalIsolation')
 cmd('b',dict(t='cursor',x=.8,y=.2,target='',u=0.,v=0.,pressed=True));wait(lambda:cursor('a','bbbb')['pressed'])
 cmd('b',dict(t='control',path='ch0.fader',value=.65));wait(lambda:fader(state('a'))==.65)
 cmd('a',dict(t='reconnect'))
 reconnecting=wait(lambda:r if (r:=report('a'))['session']['phase']=='reconnecting' else None)
 assert not reconnecting['cursors'], 'Incoming pointer retained during reconnect'
 assert fader(reconnecting['session'])==.65
 evidence['reconnectingClearsPresenceOnly']=reconnecting
 wait(lambda:state('a')['phase']=='joined' and state('a')['compatiblePeers']==1)
 assert all(not c['visible'] for c in report('a')['cursors']), 'Old pointer returned without a fresh update'
 cmd('a',dict(t='cursor',x=.4,y=.5,target='',u=0.,v=0.,pressed=False));wait(lambda:cursor('b','aaaa')['x']==.4 and not cursor('b','aaaa')['pressed']);capture('reconnect')
 cmd('b',dict(t='cursor',x=.8,y=.2,target='',u=0.,v=0.,pressed=False));wait(lambda:cursor('a','bbbb')['visible'] and not cursor('a','bbbb')['pressed']);capture('bothDirections')
 cmd('a',dict(t='handoff',peer='bbbb'));wait(lambda:state('b')['authority']=='bbbb');cmd('a',dict(t='finish'));assert clients['a'].wait(timeout=5)==0;wait(lambda:not report('b')['cursors']);capture('departureRemovesPointer')
 launch('c','join',code);wait(lambda:state('c')['clockSynced']);assert all(not c['visible'] for c in report('c')['cursors']);capture('noStaleSnapshot')
 cmd('b',dict(t='cursor',x=.7,y=.2,target='',u=0.,v=0.,pressed=False));wait(lambda:cursor('c','bbbb')['visible']);capture('successorPublishes')
 for n in ('b','c'):cmd(n,dict(t='finish'));assert clients[n].wait(timeout=5)==0
 for n in clients:assert not report(n)['errors'] and not report(n)['audioDeviceOpened'] and not report(n)['midiDeviceOpened'],report(n)
 result=dict(status='PASS',scope='Actual native session processes and application relay; ephemeral cursor presence isolated from musical facts and sequences',checks=list(evidence),WANTested=False)
 (out/'result.json').write_text(json.dumps(result,indent=2));print(json.dumps(result,indent=2))
except Exception as e:
 (out/'result.json').write_text(json.dumps(dict(status='FAIL',error=str(e)),indent=2));raise
finally:
 (out/'events.json').write_text(json.dumps(evidence,indent=2))
 for proc in clients.values():
  if proc.poll() is None:proc.kill();proc.wait(timeout=5)
 if service.poll() is None:service.stdin.close();service.wait(timeout=5)
