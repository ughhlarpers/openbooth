"""Actual native engines: timed seek and cross-author pending-intent replacement."""
import argparse,array,base64,json,math,os,pathlib,subprocess,time,wave
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);a=p.parse_args();exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);root=pathlib.Path(__file__).resolve().parents[2]
source=out/'tone.wav';samples=array.array('h')
for i in range(24000*40):samples.extend((int(12000*math.sin(i*2*math.pi*220/24000)),int(10000*math.sin(i*2*math.pi*330/24000))))
with wave.open(str(source),'wb') as f:f.setnchannels(2);f.setsampwidth(2);f.setframerate(24000);f.writeframes(samples.tobytes())
prepared=dict(prepared=True,bpm=60.,firstBeatSec=0.,key='6A',title='Timed seek acceptance',variable=False,beats=[],threeBand=base64.b64encode(bytes([30,60,90])*6000).decode(),rgb='',hotCues=[])
clients={};commands={};events={};service=None
def report(n):
 end=time.monotonic()+2
 while True:
  try:return json.loads((out/(n+'.json')).read_text(encoding='utf-8'))
  except (OSError,ValueError):
   if time.monotonic()>end:raise
   time.sleep(.005)
def deck(n):return report(n)['decks'][0]
def wait(pred,seconds=10):
 end=time.monotonic()+seconds
 while time.monotonic()<end:
  try:
   v=pred()
   if v:return v
  except (OSError,ValueError,KeyError,TypeError):pass
  time.sleep(.015)
 raise AssertionError('Timed out waiting for native timed seek')
def command(n,c):
 commands[n].append(dict(id=len(commands[n])+1,command=c));tmp=out/(n+'.tmp');tmp.write_text(json.dumps(commands[n]));end=time.monotonic()+2
 while True:
  try:os.replace(tmp,out/(n+'.commands.json'));return
  except PermissionError:
   if time.monotonic()>end:raise
   time.sleep(.005)
def launch(n,config):
 cfg=out/(n+'.config.json');cfg.write_text(json.dumps(dict(durationMs=25000,sharedTracks=True,**config)));commands[n]=[]
 clients[n]=subprocess.Popen([str(exe),'--shared-mixer-probe',str(cfg),str(out/(n+'.json'))],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(n+'-profile'))},creationflags=subprocess.CREATE_NO_WINDOW)
 wait(lambda:report(n)['audioReady'])
def capture(label):events[label]={n:report(n) for n in clients}
def load(n):command(n,dict(t='load',deck=0,source=str(source),preparation=prepared))
def q(n,on):command(n,dict(t='quantize',deck=0,on=on))
def observe_before(names,at,shared):
 rows={n:[] for n in names}
 while True:
  rs={n:report(n) for n in names}
  clocks=[r['session']['sessionNow'] if shared else r['nativeNowNs']*1e-6 for r in rs.values()]
  if max(clocks)>=at-100:break
  for n,r in rs.items():
   d=r['decks'][0];assert d['rawPosition']<6 and d['uiPosition']<6,'Seek moved before its deadline'
   rows[n].append(dict(raw=d['rawPosition'],rawHostNs=d['rawHostNs'],at=r['session']['sessionNow'] if shared else r['nativeNowNs']*1e-6))
  time.sleep(.02)
 assert all(len({v['rawHostNs'] for v in row})>=3 for row in rows.values()),'Insufficient distinct pre-deadline native frames'
 return rows
try:
 service=subprocess.Popen([str(exe.parent/'node.exe'),str(root/'native-frontend/tools/room-test-service.mjs')],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=(out/'service.log').open('w'),creationflags=subprocess.CREATE_NO_WINDOW)
 url=json.loads(service.stdout.readline())['url'];launch('a',dict(service=url,mode='host',peer='aaaa',name='A'));wait(lambda:report('a')['session']['phase']=='joined')
 launch('b',dict(service=url,mode='join',code=report('a')['session']['room'],peer='bbbb',name='B'));wait(lambda:report('b')['session']['clockSynced'] and report('a')['session']['compatiblePeers']==1)
 load('a');wait(lambda:all(deck(n)['ready'] for n in ['a','b']));command('a',dict(t='play',deck=0));wait(lambda:all(deck(n)['nativePlaying'] for n in ['a','b']));time.sleep(.2)
 anchor=max((f for f in report('b')['session']['deckFacts'] if f['t']=='deck-transport' and f['playing']),key=lambda f:f['at'])
 q('b',True);wait(lambda:100<(report('b')['session']['sessionNow']-anchor['at'])%1000<250);command('b',dict(t='seek',deck=0,position=12.))
 def seek_fact():return next((f for f in report('b')['session']['deckFacts'] if f['t']=='deck-loop' and (f.get('placement') or {}).get('pos')==12.),None)
 fact=wait(seek_fact);at=fact['at'];events['sharedSeekFact']=fact
 assert not fact['placement']['launch'] and fact['placement']['seamless']
 origin=anchor['at']-anchor['pos']/anchor['rate']*1000;phase=(at-origin)/1000
 assert abs(phase-round(phase))<.00001,'Seek timestamp is not on the master beat boundary'
 before=report('b');assert before['session']['sessionNow']<at and deck('b')['rawPosition']<6,'Seek applied early'
 capture('sharedBeforeDeadline');events['sharedPreDeadlineSamples']=observe_before(['a','b'],at,True);wait(lambda:all(deck(n)['rawPosition']>=12 for n in ['a','b']));capture('sharedAfterDeadline')
 # A newer manual seek must retire the other author's known future launch.
 future=report('a')['session']['sessionNow']+1800;command('a',dict(t='scheduled-transport',deck=0,pos=25.,rate=1.,playing=True,launch=False,seamless=False,ramp=False,at=future));wait(lambda:any(f['t']=='deck-transport' and abs(f['at']-future)<.01 for f in report('b')['session']['deckFacts']))
 q('b',False);command('b',dict(t='seek',deck=0,position=4.));wait(lambda:all(3.5<deck(n)['rawPosition']<7 for n in ['a','b']));wait(lambda:report('b')['session']['sessionNow']>future+350);capture('manualSeekRetiresOtherAuthor')
 assert all(deck(n)['rawPosition']<10 for n in ['a','b']),'Old future launch replaced the new manual seek'
 launch('s',dict(offlineSolo=True));load('s');wait(lambda:deck('s')['ready']);command('s',dict(t='play',deck=0));wait(lambda:deck('s')['nativePlaying']);time.sleep(.2)
 q('s',True);command('s',dict(t='seek',deck=0,position=12.));pending=wait(lambda:deck('s')['localPending']);assert pending['pos']==12.;capture('soloBeforeDeadline')
 events['soloPreDeadlineSamples']=observe_before(['s'],pending['at'],False)
 wait(lambda:deck('s')['rawPosition']>=12);capture('soloAfterDeadline')
 assert all(not report(n)['errors'] and report(n)['mainsPeak']==0 for n in clients)
 (out/'result.json').write_text(json.dumps(dict(status='PASS',checks=['Shared seek timestamp on master beat','Shared seek remains pending','Shared seek reaches resolved target','Manual seek retires another author future','Solo seek remains pending','Solo seek reaches resolved target'],scope='Actual same-PC native engines; hardware mains muted; no physical latency/WAN claim'),indent=2))
except Exception as e:
 (out/'result.json').write_text(json.dumps(dict(status='FAIL',error=str(e)),indent=2));raise
finally:
 (out/'events.json').write_text(json.dumps(events,indent=2))
 for c in clients.values():c.wait(timeout=35)
 if service:service.stdin.close();service.wait(timeout=8)
