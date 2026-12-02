"""Real native gesture-state relay/recovery; no audio or MIDI devices opened.

This checks state delivery only. Native musical jog binding is a separate gate.
"""
import argparse,json,os,pathlib,subprocess,time
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);a=p.parse_args();exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);root=pathlib.Path(__file__).resolve().parents[2]
service=subprocess.Popen([str(exe.parent/'node.exe'),str(root/'native-frontend/tools/room-test-service.mjs')],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=(out/'service.log').open('w'),creationflags=subprocess.CREATE_NO_WINDOW);clients={};commands={};evidence={}
def report(n):
 end=time.monotonic()+2
 while True:
  try:return json.loads((out/(n+'.json')).read_text())
  except (OSError,json.JSONDecodeError):
   if time.monotonic()>end:raise
   time.sleep(.005)
def state(n):return report(n)['session']
def jog(n,deck=0):return report(n)['decks'][deck]['jog']
def wait(test,seconds=10):
 end=time.monotonic()+seconds
 while time.monotonic()<end:
  try:
   v=test()
   if v:return v
  except (OSError,json.JSONDecodeError,KeyError,TypeError):pass
  time.sleep(.02)
 raise AssertionError('Timed out waiting for native gesture state')
def cmd(n,c):
 commands[n].append({'id':len(commands[n])+1,'command':c});dest=out/(n+'.commands.json');tmp=dest.with_suffix('.tmp');tmp.write_text(json.dumps(commands[n]));end=time.monotonic()+2
 while True:
  try:os.replace(tmp,dest);return
  except PermissionError:
   if time.monotonic()>end:raise
   time.sleep(.01)
def launch(n,mode,code=None,duration=18000):
 config=out/(n+'.config.json');config.write_text(json.dumps({'service':url,'mode':mode,'code':code,'name':n,'peer':n*4,'durationMs':duration}));commands[n]=[];clients[n]=subprocess.Popen([str(exe),'--shared-deck-state-probe',str(config),str(out/(n+'.json'))],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(n+'-profile'))},creationflags=subprocess.CREATE_NO_WINDOW);wait(lambda:state(n)['phase']=='joined')
def input(n,prior=None,active=True,pos=5.25,hand=.5):
 c={'t':'jog','deck':0,'active':active,'scratch':True,'hand':hand if active else 0.,'deadStop':not active,'pos':pos}
 if prior:c.update(gesture=prior['gesture'],startAt=prior['startAt'])
 cmd(n,c)
try:
 url=json.loads(service.stdout.readline())['url'];launch('a','host');launch('b','join',state('a')['room']);wait(lambda:state('b')['clockSynced'] and state('a')['compatiblePeers']==1)
 cmd('a',{'t':'load','deck':0,'identity':'a'*64,'duration':60});wait(lambda:report('b')['decks'][0]['load'] is not None)
 input('a');wait(lambda:jog('b') and jog('b')['peer']=='aaaa');first=jog('a');assert first['startAt']==jog('b')['startAt'];evidence['firstTouch']={n:jog(n) for n in ('a','b')}
 input('a',first,pos=7.5,hand=-.8);wait(lambda:jog('b')['pos']==7.5);old=jog('a');cmd('a',{'t':'jog-replay','fact':first});time.sleep(.15);assert jog('b')['seq']==old['seq']
 input('b',pos=9.,hand=1.);wait(lambda:all(jog(n)['peer']=='bbbb' for n in ('a','b')));second=jog('b');input('a',old,False);wait(lambda:any(f['peer']=='aaaa' and not f['active'] for f in state('b')['jogFacts']));assert all(jog(n)['peer']=='bbbb' and jog(n)['active'] for n in ('a','b'));evidence['supersededRelease']={n:jog(n) for n in ('a','b')}
 cmd('b',{'t':'reconnect'});wait(lambda:state('b')['phase']=='reconnecting');wait(lambda:state('b')['phase']=='joined' and state('b')['compatiblePeers']==1);assert jog('b')['gesture']==second['gesture']
 cmd('a',{'t':'handoff','peer':'bbbb'});wait(lambda:state('b')['authority']=='bbbb');cmd('a',{'t':'disconnect'});wait(lambda:state('b')['peers']==0);launch('c','join',state('b')['room'],8000);wait(lambda:state('c')['clockSynced'] and jog('c') and jog('c')['peer']=='bbbb');assert jog('c')['gesture']==second['gesture'];evidence['successorSnapshot']={n:jog(n) for n in ('b','c')}
 input('c',pos=11.,hand=.25);wait(lambda:all(jog(n)['peer']=='cccc' for n in ('b','c')));third=jog('c');input('b',second,False);wait(lambda:any(f['peer']=='bbbb' and not f['active'] for f in state('c')['jogFacts']));assert jog('c')['active'] and jog('b')['peer']=='cccc'
 input('c',third,False);wait(lambda:all(not jog(n)['active'] for n in ('b','c')));cmd('c',{'t':'jog-replay','fact':third});time.sleep(.15);assert not jog('b')['active']
 cmd('c',{'t':'load','deck':0,'identity':'a'*64,'duration':60});wait(lambda:all(jog(n) is None for n in ('b','c')));cmd('b',{'t':'jog-replay','fact':second});time.sleep(.15);assert jog('c') is None
 cmd('b',{'t':'load','deck':1,'identity':'a'*64,'duration':60});wait(lambda:report('c')['decks'][1]['load'] is not None);assert jog('c',1) is None;evidence['generationIsolation']={n:report(n)['decks'] for n in ('b','c')}
 for proc in clients.values():assert proc.wait(timeout=20)==0
 for n in clients:
  r=report(n);assert r['status']=='CAPTURED' and not r['errors'] and not r['audioDeviceOpened'] and not r['midiDeviceOpened'],r
 result={'status':'PASS','audioDeviceOpened':False,'midiDeviceOpened':False,'sharedJogPlaybackTested':False,'scope':'Three real native SharedSession clients over isolated same-PC application relay; gesture state/serialization/recovery only','checks':['stream start/update','canonical touch timestamp round-trip','duplicate retransmission','new touch wins','old release cannot steal the hand','reconnect','host succession snapshot','new participant can touch','terminal release','same-file reload generation isolation','deck isolation']};(out/'events.json').write_text(json.dumps(evidence,indent=2));(out/'result.json').write_text(json.dumps(result,indent=2));print(json.dumps(result,indent=2))
except Exception as e:
 (out/'events.json').write_text(json.dumps(evidence,indent=2));(out/'result.json').write_text(json.dumps({'status':'FAIL','error':str(e)},indent=2));raise
finally:
 for proc in clients.values():
  if proc.poll() is None:proc.kill();proc.wait(timeout=5)
 if service.poll() is None:
  service.stdin.close()
  try:service.wait(timeout=5)
  except subprocess.TimeoutExpired:service.kill();service.wait(timeout=5)
