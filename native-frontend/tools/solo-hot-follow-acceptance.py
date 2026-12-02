"""Actual native hot-cue deadlines, loop audio and resolved-target identity."""
import argparse,array,base64,json,math,os,pathlib,subprocess,time,wave
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);a=p.parse_args();exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);root=pathlib.Path(__file__).resolve().parents[2]
source=out/'tone.wav';samples=array.array('h')
for i in range(24000*40):
 frequency=220 if i<12*24000 else 660 if i<14*24000 else 1100
 samples.extend((int(12000*math.sin(i*2*math.pi*frequency/24000)),int(10000*math.sin(i*2*math.pi*330/24000))))
with wave.open(str(source),'wb') as f:f.setnchannels(2);f.setsampwidth(2);f.setframerate(24000);f.writeframes(samples.tobytes())
prepared=dict(prepared=True,bpm=60.,firstBeatSec=0.,key='6A',title='Timed seek acceptance',variable=False,beats=[],threeBand=base64.b64encode(bytes([30,60,90])*6000).decode(),rgb='',hotCues=[dict(hotCue=1,timeSec=4.,comment='Start',color=dict(r=255,g=80,b=40)),dict(hotCue=2,timeSec=12.,loopTimeSec=14.,comment='Loop',color=dict(r=80,g=220,b=255))])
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
 cfg=out/(n+'.config.json');cfg.write_text(json.dumps(dict(durationMs=20000,sharedTracks=True,**config)));commands[n]=[]
 clients[n]=subprocess.Popen([str(exe),'--shared-mixer-probe',str(cfg),str(out/(n+'.json'))],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(n+'-profile'))},creationflags=subprocess.CREATE_NO_WINDOW)
 wait(lambda:report(n)['audioReady'])
def capture(label):events[label]={n:report(n) for n in clients}
def load(n):command(n,dict(t='load',deck=0,source=str(source),preparation=prepared))
def q(n,on):command(n,dict(t='quantize',deck=0,on=on))
def follower():return report('s')['decks'][1]
def safe_phase():
 f=deck('s')['localTransport'];origin=f['at']-f['pos']/f['rate']*1000;beat=60000/(deck('s')['gridBpm']*abs(deck('s')['rate']));wait(lambda:100<(report('s')['nativeNowNs']*1e-6-origin)%beat<250)
def pending_hot():
 command('s',dict(t='quantize',deck=1,on=True));command('s',dict(t='hot',deck=1,slot=1));return wait(lambda:follower()['localPending'])
def phase():
 r=report('s');v=[]
 for d in r['decks'][:2]:v.append((d['rawPosition']+(r['nativeNowNs']-d['rawHostNs'])*1e-9*d['rate']-d['gridOrigin'])*d['gridBpm']/60)
 return abs((v[0]-v[1]+.5)%1-.5)
try:
 launch('s',dict(offlineSolo=True));load('s');wait(lambda:deck('s')['ready']);command('s',dict(t='load',deck=1,source=str(source),preparation={**prepared,'bpm':63.}));wait(lambda:follower()['ready'])
 command('s',dict(t='play',deck=0));command('s',dict(t='midi-button',target='d1@cdj-3000x:sync',upperBank=False));wait(lambda:follower()['syncOn']);command('s',dict(t='play',deck=1));wait(lambda:follower()['playing']);time.sleep(.3)
 safe_phase();old=pending_hot();capture('pendingAtomicHotLoop');command('s',dict(t='rate',deck=0,value=1.25));time.sleep(.1);current=follower()['localPending'];assert current and abs(current['at']-old['at'])<.00001,'Loop intent split from its transport deadline';capture('tempoWaitsForLoopDeadline')
 wait(lambda:report('s')['nativeNowNs']*1e-6>old['at']+3200);wait(lambda:abs(follower()['nominalRate']-75/63)<1e-8);errors=[]
 for i in range(10):errors.append(phase());time.sleep(.025)
 events['settledPhase']=errors;assert max(errors)<.03,errors;capture('alignedAfterOriginalDeadline')
 command('s',dict(t='rate',deck=0,value=1.));wait(lambda:abs(follower()['nominalRate']-60/63)<1e-8);time.sleep(.2);safe_phase();old=pending_hot();command('s',dict(t='rate',deck=0,value=1.2));time.sleep(.08);command('s',dict(t='quantize',deck=1,on=False));command('s',dict(t='seek',deck=1,position=25.));wait(lambda:follower()['localPending'] is None and follower()['localTransport']['pos']==25.);capture('manualReplacement')
 wait(lambda:report('s')['nativeNowNs']*1e-6>old['at']+650);assert follower()['localTransport']['slide']==0 and follower()['localTransport']['pos']==25.,'Obsolete deferred follow changed a replacement intent';capture('staleCallbackRetired')
 assert not report('s')['errors'] and report('s')['mainsPeak']==0
 (out/'result.json').write_text(json.dumps(dict(status='PASS',maximumSettledPhaseError=max(errors),checks=list(events),scope='Actual Offline Solo engine and UI/MIDI callbacks, pending hot loop, tempo follow and manual replacement; mains muted; no physical latency/WAN claim'),indent=2))
except Exception as e:
 (out/'result.json').write_text(json.dumps(dict(status='FAIL',error=str(e)),indent=2));raise
finally:
 (out/'events.json').write_text(json.dumps(events,indent=2))
 for c in clients.values():assert c.wait(timeout=25)==0
