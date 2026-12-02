import argparse,json,os,pathlib,subprocess,time
p=argparse.ArgumentParser();p.add_argument("--exe",required=True,type=pathlib.Path);p.add_argument("--out",required=True,type=pathlib.Path);args=p.parse_args()
root=pathlib.Path(__file__).resolve().parents[2];out=args.out.resolve();out.mkdir(parents=True,exist_ok=False);exe=args.exe.resolve();clients={};commands={};evidence={}
service=subprocess.Popen([str(exe.parent/'node.exe'),str(root/'native-frontend/tools/room-test-service.mjs')],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=(out/'service.log').open('w'),creationflags=subprocess.CREATE_NO_WINDOW)
def report(n):
 end=time.monotonic()+2
 while True:
  try:return json.loads((out/(n+'.json')).read_text(encoding='utf-8'))
  except (OSError,ValueError):
   if time.monotonic()>end:raise
   time.sleep(.005)
def state(n):return report(n)['session']
def wait(test,seconds=8):
 end=time.monotonic()+seconds
 while time.monotonic()<end:
  try:
   if test():return
  except (OSError,ValueError,KeyError,TypeError):pass
  time.sleep(.025)
 raise AssertionError('Timed out')
def launch(n,peer,mode,code=None,duration=60000):
 config=out/(n+'.config.json');config.write_text(json.dumps(dict(service=url,mode=mode,code=code,name=n,peer=peer,durationMs=duration)));commands[n]=[];clients[n]=subprocess.Popen([str(exe),'--shared-deck-state-probe',str(config),str(out/(n+'.json'))],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(n+'-profile'))},creationflags=subprocess.CREATE_NO_WINDOW);wait(lambda:state(n)['phase']=='joined')
def cmd(n,c):
 commands[n].append(dict(id=len(commands[n])+1,command=c));tmp=out/(n+'.tmp');tmp.write_text(json.dumps(commands[n]));os.replace(tmp,out/(n+'.commands.json'))
def own_high(n):
 return max([0]+[f['seq'] for key in ('facts','deckFacts','cueFacts','jogFacts','gridFacts') for f in state(n)[key] if f['peer']=='bbbb'])
def send(n,command):
 before=state(n)['nextAuthorSequence'];cmd(n,command);wait(lambda:state('a')['nextAuthorSequence']>=1 and own_high('a')>=before);wait(lambda:own_high(n)>=before);return own_high(n)
try:
 url=json.loads(service.stdout.readline())['url'];launch('a','aaaa','host');code=state('a')['room'];n='initial';launch(n,'bbbb','join',code);wait(lambda:state(n)['clockSynced'] and state('a')['compatiblePeers']==1)
 send(n,dict(t='load',deck=0,identity='a'*64,duration=60))
 commands_to_test=[
 ('load',dict(t='load',deck=0,identity='a'*64,duration=70)),
 ('transport',dict(t='transport',deck=0,pos=3.,rate=1.,playing=False,launch=False,seamless=False,ramp=False)),
 ('loop',dict(t='loop-edit',deck=0,state=dict(active=False,hasLoop=True,start=2.,end=4.,beats=4.,pending=None))),
 ('cue',dict(t='cue-edit',deck=0,slot=0,cue=dict(timeSec=4.,comment="Restart cue",color=dict(r=255,g=40,b=20)))),
 ('jog',dict(t='jog',deck=0,active=False,scratch=True,hand=0.,deadStop=True,pos=3.,playing=False)),
 ('grid',dict(t='grid-edit',deck=0,grid=dict(bpm=127.,origin=.2,variable=False))),
 ('control',dict(t='control',path='ch0.fader',value=.65))]
 for index,(kind,action) in enumerate(commands_to_test):
  for _ in range(3):high=send(n,action)
  assert state('a')['nextAuthorSequence']==1,'Other authors must not advance local sequence'
  evidence[kind]={'before':{x:report(x) for x in ('a',n)},'high':high}
  cmd(n,dict(t='finish'));assert clients[n].wait(timeout=5)==0;wait(lambda:state('a')['peers']==0)
  n='returned-'+str(index);launch(n,'bbbb','join',code);wait(lambda:state(n)['clockSynced'] and own_high(n)==high)
  assert state(n)['nextAuthorSequence']==high+1,(kind,state(n)['nextAuthorSequence'],high)
  new=send(n,action);assert new>high
  evidence[kind]['after']={x:report(x) for x in ('a',n)}
 # Same identity can become authority after restart, then survive another restart.
 cmd('a',dict(t='handoff',peer='bbbb'));wait(lambda:state(n)['authority']=='bbbb');cmd('a',dict(t='finish'));assert clients['a'].wait(timeout=5)==0;wait(lambda:state(n)['peers']==0)
 launch('successor','cccc','join',code);wait(lambda:state('successor')['clockSynced'] and own_high('successor')==own_high(n));cmd(n,dict(t='handoff',peer='cccc'));wait(lambda:state('successor')['authority']=='cccc');cmd(n,dict(t='finish'));assert clients[n].wait(timeout=5)==0;wait(lambda:state('successor')['peers']==0)
 n='final';launch(n,'bbbb','join',code);wait(lambda:state(n)['clockSynced'] and own_high(n)==own_high('successor'));high=own_high(n);assert state(n)['nextAuthorSequence']==high+1
 cmd(n,dict(t='load',deck=0,identity='b'*64,duration=75));wait(lambda:report('successor')['decks'][0]['load']['identity']=='b'*64);assert report('successor')['decks'][0]['load']['seq']>high;evidence['succession']={x:report(x) for x in ('successor',n)}
 for name in ('successor',n):cmd(name,dict(t='finish'));assert clients[name].wait(timeout=5)==0
 for name in clients:
  r=report(name);assert not r['errors'] and not r['audioDeviceOpened'] and not r['midiDeviceOpened'],r
 result=dict(status='PASS',checks=[k for k,_ in commands_to_test]+['successor snapshot','next edit accepted','foreign author isolated'],scope='Actual fresh native SharedSession processes; isolated same-PC application relay; no audio/MIDI devices opened',WANTested=False)
 (out/'events.json').write_text(json.dumps(evidence,indent=2));(out/'result.json').write_text(json.dumps(result,indent=2));print(json.dumps(result,indent=2))
except Exception as e:
 (out/'events.json').write_text(json.dumps(evidence,indent=2));(out/'result.json').write_text(json.dumps(dict(status='FAIL',error=str(e)),indent=2));raise
finally:
 for proc in clients.values():
  if proc.poll() is None:proc.kill();proc.wait(timeout=5)
 if service.poll() is None:service.stdin.close();service.wait(timeout=5)
