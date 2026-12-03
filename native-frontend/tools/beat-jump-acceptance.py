from audio_tone_presence import tone_presence,present
"""Actual native hot-cue deadlines, loop audio and resolved-target identity."""
import argparse,array,base64,hashlib,json,math,os,pathlib,subprocess,time,wave
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);p.add_argument('--shared',action='store_true');p.add_argument('--retained-loop-only',action='store_true',help='Check retained loop resizing using the source engine without opening devices');a=p.parse_args();exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);root=pathlib.Path(__file__).resolve().parents[2]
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
 cfg=out/(n+'.config.json');cfg.write_text(json.dumps(dict(durationMs=14000 if a.retained_loop_only else 40000,sharedTracks=True,sourceSoftware=a.retained_loop_only,**config)));commands[n]=[]
 clients[n]=subprocess.Popen([str(exe),'--shared-mixer-probe',str(cfg),str(out/(n+'.json'))],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(n+'-profile'))},creationflags=subprocess.CREATE_NO_WINDOW)
 wait(lambda:report(n)['audioReady'])
 if a.retained_loop_only:assert report(n)['sourceSoftware'] and not report(n)['audioDeviceOpened']
def capture(label):events[label]={n:report(n) for n in clients}
def load(n):command(n,dict(t='load',deck=0,source=str(source),preparation=prepared))
def q(n,on):command(n,dict(t='quantize',deck=0,on=on))
def d(n):return report(n)['decks'][0]
def clock(r):return r['session']['sessionNow'] if a.shared else r['nativeNowNs']*1e-6
def all_at(position):return all(abs(d(n)['uiPosition']-position)<.002 and abs(d(n)['position']-position)<.002 for n in names)
def seek(position):command(driver,dict(t='seek',deck=0,position=position));wait(lambda:all(abs(d(n)['uiPosition']-position)<.002 for n in names))
def pause():
 if d(driver)['playing'] or d(driver)['queuedStart']:command(driver,dict(t='play',deck=0))
 wait(lambda:all(not d(n)['nativePlaying'] and not d(n)['playing'] for n in names))
def play():command(driver,dict(t='play',deck=0));wait(lambda:all(d(n)['nativePlaying'] and d(n)['playing'] for n in names))
fixture_number=0
def load_fixture(value):
 global fixture_number
 fixture_number+=1;raw=bytearray(source.read_bytes());raw[46:48]=fixture_number.to_bytes(2,'little',signed=True);fixture=out/('fixture-'+str(fixture_number)+'.wav');fixture.write_bytes(raw);identity=hashlib.sha256(raw).hexdigest()
 command(names[0],dict(t='load',deck=0,source=str(fixture),preparation=value));wait(lambda:all(d(n)['ready'] and d(n)['identity']==identity and d(n)['gridVariable']==value['variable'] and abs(d(n)['gridBpm']-value['bpm'])<1e-8 and (not value['variable'] or abs(d(n)['gridLastBeat']-value['beats'][-1]['timeSec'])<1e-8) for n in names))
def loop(start,end,inside):
 if d(driver)['loop']['active']:command(driver,dict(t='auto-loop',deck=0));wait(lambda:all(not d(n)['loop']['active'] for n in names))
 seek(start);command(driver,dict(t='manual-in',deck=0));wait(lambda:all(d(n)['loop']['pending']==start for n in names));seek(end);command(driver,dict(t='manual-out',deck=0));wait(lambda:all(d(n)['loop']['active'] and d(n)['loop']['start']==start and d(n)['loop']['end']==end for n in names));seek(inside)
def safe_phase():
 r=report(driver);f=d(driver)['transportAtNow'] if a.shared else d(driver)['localTransport'];origin=f['at']-f['pos']/f['rate']*1000;beat=60000/(d(driver)['gridBpm']*abs(f['rate']));wait(lambda:100<(clock(report(driver))-origin)%beat<250)
def button(direction,size=6):command(driver,dict(t='beat-jump',deck=0,direction=direction,sizeId=size))
def timed_jump(direction,size,count,label):
 safe_phase();r=report(driver);anchor=d(driver)['transportAtNow'] if a.shared else d(driver)['localTransport'];seq=max((v['seq'] for v in r['session']['deckFacts'] if v['peer']==driver*4),default=0) if a.shared else 0
 button(direction,size)
 if a.shared:f=wait(lambda:next((v for v in report(driver)['session']['deckFacts'] if v['t']=='deck-loop' and v['peer']==driver*4 and v['seq']>seq),None))
 else:
  p=wait(lambda:d(driver)['localPending']);f=dict(at=p['at'],placement=p)
 expected=anchor['pos']+(f['at']-anchor['at'])*anchor['rate']/1000+direction*count;assert abs(f['placement']['pos']-expected)<.002,(label,f,expected);events[label]=dict(fact=f,anchor=anchor,expectedTarget=expected);return f['at']
def before(at,low,high,label):
 rows={n:[] for n in names}
 while True:
  rs={n:report(n) for n in names}
  if max(clock(r) for r in rs.values())>=at-200:break
  for n,r in rs.items():
   v=r['decks'][0];assert low<=v['uiPosition']<high,(label,n,v['uiPosition']);rows[n].append(dict(at=clock(r),ui=v['uiPosition'],raw=v['rawPosition'],host=v['rawHostNs']))
  time.sleep(.02)
 assert all(len({v['host'] for v in row})>=3 for row in rows.values());events[label]=rows

def audio(label,wanted):
 stamps={n:(((out/(n+'-capture.f32')).stat().st_mtime_ns if (out/(n+'-capture.f32')).exists() else 0),report(n)['nativeNowNs']) for n in names}
 for n in names:command(n,dict(t='finish-capture',save=True))
 wait(lambda:all((out/(n+'-capture.f32')).exists() and (out/(n+'-capture.f32')).stat().st_mtime_ns!=stamps[n][0] and report(n)['nativeNowNs']>stamps[n][1] for n in names))
 results={}
 for n in names:
  raw=(out/(n+'-capture.f32')).read_bytes();v=array.array('f');v.frombytes(raw);assert len(v)>1000 and len(v)==report(n)['capturedAudio']['frames'] and all(math.isfinite(x) for x in v)
  measured=tone_presence(v);scores=measured['scores'];results[n]=dict(**measured,frames=len(v));(out/(n+'-'+label+'.f32')).write_bytes(raw)
  if wanted==0:assert all(x==0 for x in v)
  else:assert present(measured,wanted),(label,n,measured)
 events[label]=results

def begin():
 for n in names:command(n,dict(t='begin-capture'))
def settled_pair():
 if not a.shared:return
 time.sleep(.25);errors=[]
 for _ in range(8):
  rs={n:report(n) for n in names};times={n:r['session']['sessionNow']+(r['decks'][0]['rawHostNs']-r['nativeNowNs'])*1e-6 for n,r in rs.items()};at=max(times.values());positions=[]
  for n,r in rs.items():
   v=r['decks'][0];g=v['loop'];assert g['active'] and abs(g['start'])<1e-8 and abs(g['end']-4)<1e-8
   raw=v['rawPosition']+(at-times[n])*.001*v['rate'];positions.append(raw%4)
  delta=abs(positions[0]-positions[1]);errors.append(min(delta,4-delta));time.sleep(.02)
 events['settledVariableLoopAlignment']=dict(foldedErrorSeconds=errors,maximumMs=max(errors)*1000,scope='Native render-clock samples projected to common session time; whole-loop offsets folded; no capture-buffer or DAC alignment claim')
 assert max(errors)<.03,errors

def verify_retained_loop():
 gradient={**prepared,'bpm':120.,'variable':True,'beats':[dict(timeSec=v) for v in [0,1,2,3,4]+[4.2+.2*i for i in range(180)]]}
 load_fixture(gradient);q(driver,False);loop(4.,4.8,4.1)
 def retained(active,end,beats):
  return all((geometry:=d(n)['loop'])['active']==active and geometry['hasLoop']
             and abs(geometry['start']-4)<1e-8 and abs(geometry['end']-end)<1e-8
             and abs(geometry['beats']-beats)<1e-8 for n in names)
 wait(lambda:retained(True,4.8,4));command(driver,dict(t='reloop',deck=0));wait(lambda:retained(False,4.8,4))
 paused_positions={n:d(n)['position'] for n in names}
 def still_paused():
  rows={n:d(n) for n in names}
  return all(not row['nativePlaying'] and not row['playing'] and abs(row['uiPosition']-4.1)<.002
             and abs(row['position']-paused_positions[n])<.002 for n,row in rows.items())
 assert still_paused();command(driver,dict(t='loop-resize',deck=0,factor=.5))
 wait(lambda:all(abs(d(n)['loop']['beats']-2)<1e-8 for n in names));capture('inactiveResize')
 assert retained(False,4.4,2) and still_paused(),'Resize left stale boundaries on the retained loop or moved transport'
 command(driver,dict(t='reloop',deck=0));wait(lambda:retained(True,4.4,2));assert still_paused();capture('resizedReloop')
 command(driver,dict(t='loop-resize',deck=0,factor=.5));wait(lambda:retained(True,4.2,1));assert still_paused();capture('activeResizeAfterReloop')
 play();wait(lambda:all(d(n)['rawPosition']>4.45 and 4<=d(n)['renderedPosition']<4.2 for n in names));capture('resizedNativeWrap')
 assert all(not report(n)['errors'] and report(n)['mainsPeak']==0 for n in names)

try:
 if a.shared:
  service=subprocess.Popen([str(exe.parent/'node.exe'),str(root/'native-frontend/tools/room-test-service.mjs')],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=(out/'service.log').open('w'),creationflags=subprocess.CREATE_NO_WINDOW);url=json.loads(service.stdout.readline())['url'];launch('a',dict(service=url,mode='host',peer='aaaa',name='A'));wait(lambda:report('a')['session']['phase']=='joined');launch('b',dict(service=url,mode='join',code=report('a')['session']['room'],peer='bbbb',name='B'));wait(lambda:report('b')['session']['clockSynced'] and report('a')['session']['compatiblePeers']==1);names=['a','b'];driver='b'
 else:launch('s',dict(offlineSolo=True,**({'service':'http://127.0.0.1:1'} if a.retained_loop_only else {})));names=['s'];driver='s'
 if a.retained_loop_only:
  verify_retained_loop()
  (out/'result.json').write_text(json.dumps(dict(status='PASS',shared=a.shared,checks=list(events),scope='Native source software playback without audio devices'),indent=2))
  raise SystemExit(0)
 variable={**prepared,'bpm':120.,'variable':True,'beats':[dict(timeSec=v) for v in [0,.5,1.1,1.9,2.7,3.6]+[4.1+.5*i for i in range(72)]]};load_fixture(variable);seek(.8);button(1,3);wait(lambda:all_at(1.5));command(driver,dict(t='midi-button',target='d0@cdj-3000x:beatjumpl',upperBank=False));wait(lambda:all_at(.8));capture('variablePausedButtonAndMIDI')
 if a.shared:
  at=report('a')['session']['sessionNow']+1800;command('a',dict(t='scheduled-transport',deck=0,pos=25.,rate=1.,playing=True,launch=False,seamless=False,ramp=False,at=at));old=wait(lambda:next((v for v in report('b')['session']['deckFacts'] if v['t']=='deck-transport' and abs(v['at']-at)<.01),None));begin();button(1,3);wait(lambda:all_at(1.5));command('a',dict(t='plan-replay',facts=[old]));wait(lambda:report('b')['session']['sessionNow']>at+350);audio('retiredOtherAuthorLaunch',0);assert all(not d(n)['nativePlaying'] for n in names);capture('manualJumpRetiresQueuedLaunch')
 load_fixture(prepared);seek(5.);play();command(driver,dict(t='rate',deck=0,value=1.1));wait(lambda:all(abs(d(n)['rate']-1.1)<1e-8 for n in names));q(driver,True);at=timed_jump(1,6,8,'pitchedProjectedLanding');before(at,4,8,'pitchedBeforeDeadline');wait(lambda:all(clock(report(n))>at+120 and d(n)['rawPosition']>14 for n in names));capture('pitchedAfterDeadline');pause();command(driver,dict(t='rate',deck=0,value=1.));wait(lambda:all(abs(d(n)['rate']-1.)<1e-8 for n in names));q(driver,False);loop(4.,6.,5.);play();q(driver,True);begin();at=timed_jump(1,6,8,'loopForwardLanding');before(at,4,6,'loopForwardBeforeDeadline');audio('loopForwardBeforeAudio',220)
 wait(lambda:all(12<=d(n)['renderedPosition']<14 and d(n)['loop']['start']==12 and d(n)['loop']['end']==14 for n in names));begin();time.sleep(.2);audio('loopForwardAfterAudio',660);wait(lambda:all(d(n)['rawPosition']>16.2 and 12<=d(n)['renderedPosition']<14 for n in names));capture('translatedLoopWrapped')
 begin();at=timed_jump(-1,6,8,'loopBackwardLanding');before(at,12,14,'loopBackwardBeforeDeadline');audio('loopBackwardBeforeAudio',660);wait(lambda:all(4<=d(n)['renderedPosition']<6 and d(n)['loop']['start']==4 for n in names));begin();time.sleep(.2);audio('loopBackwardAfterAudio',220);pause();q(driver,False);button(-1,9);wait(lambda:all(d(n)['loop']['start']==0 and d(n)['loop']['end']==2 and 0<=d(n)['uiPosition']<2 for n in names));capture('loopClampedAtFileStart')
 loop(32.,36.,33.);button(1,6);wait(lambda:'beyond the track' in report(driver)['message']);assert all(d(n)['loop']['start']==32 and d(n)['loop']['end']==36 and abs(d(n)['uiPosition']-33)<.002 for n in names);capture('endBoundaryRejectedWithoutMutation')
 gradient={**prepared,'variable':True,'beats':[dict(timeSec=v) for v in [0,1,2,3,4]+[4.2+.2*i for i in range(180)]]};load_fixture(gradient);loop(0.,4.,3.9);button(1,5);wait(lambda:all(abs(d(n)['loop']['start']-4)<1e-8 and abs(d(n)['loop']['end']-4.8)<1e-8 and abs(d(n)['uiPosition']-4.78)<.002 for n in names));capture('variableLoopPreservesBeatCoordinates');play();wait(lambda:all(d(n)['rawPosition']>6 and 4<=d(n)['renderedPosition']<4.8 for n in names));button(-1,5);wait(lambda:all(abs(d(n)['loop']['start'])<1e-8 and abs(d(n)['loop']['end']-4)<1e-8 and 0<=d(n)['renderedPosition']<4 for n in names));capture('variableWrappedLoopReturn')
 settled_pair();assert all(not report(n)['errors'] and report(n)['mainsPeak']==0 for n in names)
 (out/'result.json').write_text(json.dumps(dict(status='PASS',shared=a.shared,checks=list(events),scope='Actual native Solo/shared button and MIDI paths, pitched pending jump, constant/variable loop geometry, audio tones and boundaries; muted hardware mains; no physical latency or WAN claim'),indent=2))
except Exception as e:
 (out/'result.json').write_text(json.dumps(dict(status='FAIL',error=str(e)),indent=2));raise
finally:
 (out/'events.json').write_text(json.dumps(events,indent=2));failures=[]
 for n,c in clients.items():
  code=c.wait(timeout=45);r=report(n)
  if code!=0 or r['errors'] or r['mainsPeak']!=0 or r['recordingReport']['droppedFrames']!=0:failures.append(dict(client=n,exitCode=code,errors=r['errors'],recording=r['recordingReport']))
 if service:service.stdin.close();service.wait(timeout=8)
 if failures:(out/'result.json').write_text(json.dumps(dict(status='FAIL',cleanup=failures),indent=2));raise AssertionError(failures)
