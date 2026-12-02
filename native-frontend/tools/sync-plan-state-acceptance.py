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
def deck(n):return report(n)['decks'][0]
def control(n,path):return next((v for v in state(n)['controls'] if v['path']==path),None)
def stages(n):return [f for f in state(n)['deckFacts'] if f.get('slide',0)>0]
def plan(at,pos=10.,duration=400.):
 first=dict(deck=0,at=at,pos=pos,rate=1.1,playing=True,launch=False,seamless=True,ramp=False,slide=1);last={**first,'at':at+duration,'pos':pos+1.1*duration/1000,'rate':1.,'slide':2};return [first,last]
try:
 url=json.loads(service.stdout.readline())['url'];launch('a','aaaa','host');code=state('a')['room'];launch('b','bbbb','join',code);wait(lambda:state('b')['clockSynced'] and state('a')['compatiblePeers']==1)
 cmd('a',dict(t='load',deck=0,identity='a'*64,duration=60));wait(lambda:deck('b')['load'] is not None);cmd('a',dict(t='transport',deck=0,pos=3.,rate=1.,playing=False,launch=False,seamless=False,ramp=False));wait(lambda:deck('b')['transportAtNow'] is not None)
 for i in range(4):cmd('b',dict(t='control',path='deck'+str(i)+'.syncOn',value=1))
 cmd('b',dict(t='control',path='session.masterDeck',value=3));wait(lambda:all(control('a','deck'+str(i)+'.syncOn') for i in range(4)) and control('a','session.masterDeck'))
 at=state('a')['sessionNow'];cmd('a',dict(t='control',path='deck0.syncOn',value=1,at=at));cmd('b',dict(t='control',path='deck0.syncOn',value=0,at=at));wait(lambda:all(control(n,'deck0.syncOn')['value']==0 and control(n,'deck0.syncOn')['peer']=='bbbb' for n in ('a','b')));evidence['controls']={n:report(n) for n in clients}
 counts={n:deck(n)['callbacks'] for n in clients};cmd('a',dict(t='sync-plan',deck=0,plan=plan(state('a')['sessionNow']+1600)));wait(lambda:all(len(stages(n))==2 and deck(n)['callbacks']==counts[n]+1 for n in clients));evidence['atomic']={n:report(n) for n in clients};facts=stages('a');before=json.dumps(state('a')['deckFacts'],sort_keys=True);seq=state('a')['nextAuthorSequence'];bad=plan(state('a')['sessionNow']+1500);bad[1]['pos']=80;cmd('a',dict(t='sync-plan-invalid',deck=0,plan=bad));time.sleep(.12);assert state('a')['nextAuthorSequence']==seq and json.dumps(state('a')['deckFacts'],sort_keys=True)==before
 cmd('a',dict(t='sync-plan-replay',facts=facts));time.sleep(.15);assert all(deck(n)['callbacks']==counts[n]+1 for n in clients);evidence['duplicates']={n:report(n) for n in clients}
 cmd('a',dict(t='transport',deck=0,pos=9.,rate=1.,playing=False,launch=False,seamless=False,ramp=False));wait(lambda:all(not stages(n) and deck(n)['transport']['pos']==9 for n in clients));cmd('a',dict(t='sync-plan-replay',facts=facts));time.sleep(.2);assert all(not stages(n) and deck(n)['transport']['pos']==9 for n in clients);evidence['supersession']={n:report(n) for n in clients}
 cmd('a',dict(t='sync-plan',deck=0,plan=plan(state('a')['sessionNow']+5000,12.)));wait(lambda:all(len(stages(n))==2 for n in clients));saved=stages('a');cmd('b',dict(t='reconnect'));wait(lambda:state('b')['phase']=='reconnecting');wait(lambda:state('b')['clockSynced'] and state('b')['phase']=='joined' and stages('b')==saved);evidence['reconnect']={n:report(n) for n in clients}
 # The first playing plan selects loaded deck 0 over the stopped/unloaded
 # explicit master 3; that automatic shared choice must survive succession.
 wait(lambda:all(control(n,'session.masterDeck')['value']==0 for n in ('a','b')))
 cmd('a',dict(t='handoff',peer='bbbb'));wait(lambda:state('b')['authority']=='bbbb');cmd('a',dict(t='finish'));assert clients['a'].wait(timeout=5)==0;wait(lambda:state('b')['peers']==0);launch('c','cccc','join',code);wait(lambda:state('c')['clockSynced'] and stages('c')==saved and control('c','session.masterDeck')['value']==0 and control('c','deck0.syncOn')['value']==0 and all(control('c','deck'+str(i)+'.syncOn')['value']==1 for i in range(1,4)));evidence['successorSnapshot']={n:report(n) for n in ('b','c')}
 cmd('c',dict(t='sync-plan',deck=0,plan=plan(state('c')['sessionNow']+700,15.)));wait(lambda:all(any(f['peer']=='cccc' for f in stages(n)) for n in ('b','c')));evidence['newAuthor']={n:report(n) for n in ('b','c')}
 for n in ('b','c'):cmd(n,dict(t='finish'));assert clients[n].wait(timeout=5)==0
 for n in clients:
  r=report(n);assert not r['errors'] and not r['audioDeviceOpened'] and not r['midiDeviceOpened'],r
 result=dict(status='PASS',scope='Three actual native session processes, two connected at once through isolated same-PC application relay; no audio/MIDI devices opened',checks=['five-path sync/master journal validation','control conflict','single callback per complete pair','invalid pair rollback without sequence consumption','duplicate retransmission','manual same-author retirement','stale pair cannot resurrect','reconnect retains pending stages','successor snapshot retains stages and controls','new author can schedule'],WANTested=False)
 (out/'events.json').write_text(json.dumps(evidence,indent=2));(out/'result.json').write_text(json.dumps(result,indent=2));print(json.dumps(result,indent=2))
except Exception as e:
 (out/'events.json').write_text(json.dumps(evidence,indent=2));(out/'result.json').write_text(json.dumps(dict(status='FAIL',error=str(e)),indent=2));raise
finally:
 for proc in clients.values():
  if proc.poll() is None:proc.kill();proc.wait(timeout=5)
 if service.poll() is None:service.stdin.close();service.wait(timeout=5)
