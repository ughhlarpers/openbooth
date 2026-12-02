"""Two actual native clients: another DJ cancels a known future shared launch."""
import argparse,array,base64,json,math,os,pathlib,subprocess,time,wave
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);p.add_argument('--basic',action='store_true');a=p.parse_args();exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);root=pathlib.Path(__file__).resolve().parents[2]
source=out/'tone.wav';data=array.array('h')
for i in range(24000*30):data.extend((int(12000*math.sin(i*2*math.pi*220/24000)),int(10000*math.sin(i*2*math.pi*330/24000))))
with wave.open(str(source),'wb') as f:f.setnchannels(2);f.setsampwidth(2);f.setframerate(24000);f.writeframes(data.tobytes())
prepared=dict(prepared=True,bpm=120.,firstBeatSec=0.,key='6A',title='Queued launch acceptance',variable=False,beats=[],threeBand=base64.b64encode(bytes([30,60,90])*4500).decode(),rgb='',hotCues=[])
service=subprocess.Popen([str(exe.parent/'node.exe'),str(root/'native-frontend/tools/room-test-service.mjs')],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=(out/'service.log').open('w'),creationflags=subprocess.CREATE_NO_WINDOW);clients={};commands={};events={}
def report(n):
 end=time.monotonic()+2
 while True:
  try:return json.loads((out/(n+'.json')).read_text(encoding='utf-8'))
  except (OSError,ValueError):
   if time.monotonic()>end:raise
   time.sleep(.005)
def wait(pred,seconds=10):
 end=time.monotonic()+seconds
 while time.monotonic()<end:
  try:
   value=pred()
   if value:return value
  except (OSError,ValueError,KeyError,TypeError):pass
  time.sleep(.025)
 raise AssertionError('Timed out waiting for shared launch test')
def command(n,c):
 commands[n].append(dict(id=len(commands[n])+1,command=c));tmp=out/(n+'.tmp');tmp.write_text(json.dumps(commands[n]));end=time.monotonic()+2
 while True:
  try:os.replace(tmp,out/(n+'.commands.json'));return
  except PermissionError:
   if time.monotonic()>end:raise
   time.sleep(.005)
def capture(label):events[label]={n:report(n) for n in clients}
def deck(n):return report(n)['decks'][0]
def launch(n,mode,code=None,peer=None):
 cfg=out/(n+'.config.json');cfg.write_text(json.dumps(dict(service=url,mode=mode,code=code,peer=peer or n*4,name=n,durationMs=20000 if a.basic else 45000,sharedTracks=True)));commands[n]=[]
 clients[n]=subprocess.Popen([str(exe),'--shared-mixer-probe',str(cfg),str(out/(n+'.json'))],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(n+'-profile'))},creationflags=subprocess.CREATE_NO_WINDOW)
 wait(lambda:report(n)['audioReady'] and report(n)['session']['phase']=='joined')
try:
 url=json.loads(service.stdout.readline())['url'];launch('a','host');launch('b','join',report('a')['session']['room']);wait(lambda:report('b')['session']['clockSynced'] and report('a')['session']['compatiblePeers']==1)
 command('a',dict(t='load',deck=0,source=str(source),preparation=prepared));wait(lambda:all(deck(n)['ready'] for n in clients));capture('bothReadyPaused')
 at=report('a')['session']['sessionNow']+2000;command('a',dict(t='scheduled-transport',deck=0,pos=3.,rate=1.,playing=True,launch=False,seamless=False,ramp=False,at=at));wait(lambda:all(deck(n)['queuedStart'] for n in clients));capture('hostQueuedLaunch')
 future=next(f for f in report('a')['session']['deckFacts'] if f['t']=='deck-transport' and f['peer']=='aaaa' and abs(f['at']-at)<.001)
 command('b',dict(t='play',deck=0));time.sleep(.3);capture('guestPressedCancel')
 wait(lambda:all(report(n)['session']['sessionNow']>at+650 for n in clients));capture('afterRetiredDeadline')
 assert all(not deck(n)['nativePlaying'] and not deck(n)['playing'] and not deck(n)['queuedStart'] for n in clients),'A cancelled remote launch resumed after its original deadline'
 if not a.basic:
  assert any(f['t']=='deck-retire' and f['cancelPeer']=='aaaa' and f['through']>=future['seq'] for f in report('b')['session']['deckFacts'])
  for _ in range(3):command('a',dict(t='plan-replay',facts=[future]))
  time.sleep(.35);assert all(not deck(n)['nativePlaying'] and not deck(n)['queuedStart'] for n in clients);capture('delayedDuplicateDoesNotResume')
  room=report('b')['session']['room'];command('a',dict(t='disconnect'));wait(lambda:report('b')['session']['authority']=='bbbb');capture('hostSuccessionKeepsCancellation')
  launch('c','join',room,peer='aaaa');wait(lambda:report('c')['session']['clockSynced'] and deck('c')['ready']);assert report('c')['session']['nextAuthorSequence']>future['seq'];assert not deck('c')['nativePlaying'] and not deck('c')['queuedStart'];capture('coldFormerAuthorRestoresRetirement')
  command('c',dict(t='play',deck=0));wait(lambda:all(deck(n)['nativePlaying'] for n in ('b','c')));capture('freshAuthorCanPlayAboveRetiredFloor')
  command('c',dict(t='play',deck=0));wait(lambda:all(not deck(n)['playing'] for n in ('b','c')))
  reverse=report('b')['session']['sessionNow']+2000;command('b',dict(t='scheduled-transport',deck=0,pos=5.,rate=1.,playing=True,launch=False,seamless=False,ramp=False,at=reverse));wait(lambda:all(deck(n)['queuedStart'] for n in ('b','c')));command('c',dict(t='play',deck=0));wait(lambda:all(not deck(n)['queuedStart'] for n in ('b','c')));wait(lambda:report('b')['session']['sessionNow']>reverse+650);assert all(not deck(n)['nativePlaying'] for n in ('b','c'));capture('reverseAuthorCancelsSuccessorLaunch')
  loop_at=report('b')['session']['sessionNow']+2000;command('b',dict(t='loop-edit',deck=0,state=dict(active=True,hasLoop=True,start=6.,end=8.,beats=4.,pending=None),placement=dict(pos=6.,rate=1.,playing=True,launch=False,seamless=False,ramp=False),at=loop_at));wait(lambda:all(deck(n)['queuedStart'] for n in ('b','c')));capture('queuedHotLoopPlacement');command('c',dict(t='play',deck=0));wait(lambda:all(not deck(n)['queuedStart'] for n in ('b','c')));wait(lambda:report('b')['session']['sessionNow']>loop_at+1000);assert all(not deck(n)['nativePlaying'] and not deck(n)['loop']['active'] for n in ('b','c'));capture('cancelledLoopPlacementStaysRetired')
  command('c',dict(t='seek',deck=0,position=7.25));command('c',dict(t='play',deck=0));wait(lambda:all(deck(n)['nativePlaying'] for n in ('b','c')));time.sleep(1.8);assert all(deck(n)['renderedPosition']>8.5 for n in ('b','c')),'Retired loop geometry still wraps the real native playhead';capture('nativePlaybackCrossesOldLoopBoundary');command('c',dict(t='play',deck=0));wait(lambda:all(not deck(n)['playing'] for n in ('b','c')))
  pair_at=report('b')['session']['sessionNow']+1500
  plan=[dict(deck=0,at=pair_at,pos=12.,rate=1.05,playing=True,launch=False,seamless=True,ramp=False,slide=1),dict(deck=0,at=pair_at+400,pos=12.42,rate=1.,playing=True,launch=False,seamless=True,ramp=False,slide=2)]
  command('b',dict(t='sync-plan',deck=0,plan=plan));wait(lambda:all(deck(n)['queuedStart'] for n in ('b','c')));capture('queuedTwoStageCorrection');command('c',dict(t='play',deck=0));wait(lambda:all(not deck(n)['queuedStart'] for n in ('b','c')));time.sleep(.2)
  for n in ('b','c'):command(n,dict(t='begin-capture'))
  while report('b')['session']['sessionNow']<pair_at+1000:
   assert all(not deck(n)['nativePlaying'] for n in ('b','c')),'Retired correction stage briefly resumed native playback'
   time.sleep(.025)
  for n in ('b','c'):command(n,dict(t='finish-capture'))
  wait(lambda:all(report(n)['capturedAudio'] is not None for n in ('b','c')));assert all(report(n)['capturedAudio']['finite'] and report(n)['capturedAudio']['acRms']<.0001 for n in ('b','c')),'Retired correction produced audible programme samples';capture('bothCorrectionStagesStaySilent')
 assert all(report(n)['mainsPeak']==0 and not report(n)['errors'] for n in clients)
 result=dict(status='PASS',checks=list(events),nativeCapability='syncui-18' if not a.basic else None,scope='Actual native clients on an isolated same-PC relay with muted real engines. Basic: guest cancellation; extended: replay, succession, cold original-author recovery, reverse cancellation and loop placement. No physical/WAN evidence.')
 (out/'result.json').write_text(json.dumps(result,indent=2));print(json.dumps(result,indent=2))
except Exception as e:
 (out/'result.json').write_text(json.dumps(dict(status='FAIL',error=str(e)),indent=2));raise
finally:
 (out/'events.json').write_text(json.dumps(events,indent=2))
 for proc in clients.values():
  if proc.poll() is None:
   try:proc.wait(timeout=55)
   except subprocess.TimeoutExpired:proc.kill();proc.wait(timeout=5)
 if service.poll() is None:service.stdin.close();service.wait(timeout=5)
