"""Native quantization UI/MIDI, shared recovery and isolated preference acceptance."""
import argparse,array,base64,json,math,os,pathlib,shutil,struct,subprocess,tempfile,time,wave
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);p.add_argument('--loop',action='store_true');p.add_argument('--lead-ms',type=int,default=2500);a=p.parse_args();assert 2000<=a.lead_ms<=15000;exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);root=pathlib.Path(__file__).resolve().parents[2]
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

def setting(n,deck=0):return report(n)['decks'][deck]['quantization']
def capture(label):evidence[label]={n:report(n) for n in clients}
def all_setting(value,names):return all(setting(n)==value for n in names)
def choose(n,division,on=True):command(n,dict(t='quantize',deck=0,division=division,on=on))
try:
 url=json.loads(service.stdout.readline())['url'];launch('a','host',duration=45000);launch('b','join',state('a')['room'],duration=45000);wait(lambda:state('b')['clockSettled'] and state('a')['compatiblePeers']==1)
 assert all_setting(10,['a','b']);choose('a',3);wait(lambda:all_setting(3,['a','b']));capture('halfBeatShared');command('b',dict(t='cursor-snapshot'));wait(lambda:(out/'b-cursor.png').exists())
 choose('b',5,False);wait(lambda:all_setting(11,['a','b']));command('a',dict(t='midi-button',target='d0@cdj-3000x:quantize'));wait(lambda:all_setting(5,['a','b']));capture('MIDIToggleRetainsBar')
 command('b',dict(t='midi-axis',target='midi:d0.quantize-division',mode='relative-2c',value=1));wait(lambda:all_setting(6,['a','b']));command('a',dict(t='midi-axis',target='midi:d0.quantize-division',mode='relative-2c',value=127));wait(lambda:all_setting(5,['a','b']));capture('MIDIRotaryDivision')
 code=state('a')['room'];command('b',dict(t='leave-room'));wait(lambda:state('b')['phase']=='offline' and state('a')['peers']==0)
 launch('c','join',code,duration=43000);wait(lambda:state('c')['clockSettled'] and all_setting(5,['a','b','c']));capture('ColdSnapshotRetainsSetting')
 command('a',dict(t='leave-room'));wait(lambda:state('a')['phase']=='offline' and state('c')['authority']=='cccc');assert all_setting(5,['a','b','c']);capture('HostSuccessionAndSoloRetention')
 choose('c',6);wait(lambda:setting('c')==6);command('b',dict(t='enter-room',config=dict(service=url,mode='join',code=code,peer='bbbb',name='b',sharedTracks=True)));wait(lambda:state('b')['phase']=='joined' and state('b')['clockSettled'] and all_setting(6,['b','c']));assert setting('a')==5;command('c',dict(t='reconnect'));wait(lambda:state('c')['phase']=='reconnecting');evidence['reconnectingPhase']=report('c');wait(lambda:state('c')['phase']=='joined' and state('c')['clockSettled'] and all_setting(6,['b','c']));capture('ReconnectRetainsDivision')
 command('b',dict(t='load',deck=0,source=str(source),preparation=prepared));wait(lambda:all(report(n)['decks'][0]['ready'] for n in ['b','c']))
 for division,period in [(1,62.5),(2,125.),(3,250.),(4,500.),(5,2000.),(6,8000.)]:
  choose('b',division);wait(lambda:all_setting(division,['b','c']));prior=report('b')['decks'][0]['transportAtNow'];origin=prior['at']+(0-prior['pos'])/prior['rate']*1000;seq=state('b')['nextAuthorSequence'];command('b',dict(t='hot',deck=0,slot=0));
  def fact(n):return next((f for f in state(n)['deckFacts'] if f['t']=='deck-loop' and f['peer']=='bbbb' and f['seq']>=seq and isinstance(f.get('placement'),dict) and f['placement']['playing']),None)
  wait(lambda:all(fact(n) for n in ['b','c']));f=fact('b');residue=(f['at']-origin)%period;assert min(residue,period-residue)<.1,(division,f['at'],origin,residue);assert all(abs(fact(n)['at']-f['at'])<1e-6 and fact(n)['placement']['pos']==2. for n in ['b','c']);evidence['division'+str(division)]=dict(origin=origin,periodMs=period,fact=f)
  if division==6:
   choose('c',1);wait(lambda:all_setting(1,['b','c']));assert all(fact(n)['at']==f['at'] and fact(n)['placement']['pos']==2. for n in ['b','c']);evidence['pendingDeadlineUnchangedBySetting']=dict(fact=f);choose('b',6);wait(lambda:all_setting(6,['b','c']))
  command('b',dict(t='play',deck=0));wait(lambda:all(not report(n)['decks'][0]['queuedStart'] and not report(n)['decks'][0]['playing'] for n in ['b','c']));command('b',dict(t='seek',deck=0,position=0));time.sleep(.05)
 for proc in clients.values():assert proc.wait(timeout=45)==0
 for n in clients:assert not report(n)['errors'] and report(n)['mainsPeak']==0 and report(n)['recordingReport']['droppedFrames']==0
 saved=out/'a-profile/SyzygyNativePreview/deck-controls.json';values=json.loads(saved.read_text())['quantization'];assert values[0]==5;assert json.loads((out/'b-profile/SyzygyNativePreview/deck-controls.json').read_text())['quantization'][0]==6
 config=out/'restore.config.json';config.write_text(json.dumps(dict(offlineSolo=True,durationMs=2500)));restore=subprocess.Popen([str(exe),'--shared-mixer-probe',str(config),str(out/'restore.json')],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/'a-profile')},creationflags=subprocess.CREATE_NO_WINDOW);clients['restore']=restore;wait(lambda:report('restore')['audioReady'] and setting('restore')==5);assert restore.wait(timeout=8)==0;evidence['restoredPreferences']=report('restore')
 saved.write_text(json.dumps(dict(version=1,quantization=[0,13,1.5,3])));bad=subprocess.Popen([str(exe),'--shared-mixer-probe',str(config),str(out/'invalid.json')],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/'a-profile')},creationflags=subprocess.CREATE_NO_WINDOW);clients['invalid']=bad;wait(lambda:report('invalid')['audioReady'] and [setting('invalid',i) for i in range(4)]==[10,10,10,3]);assert bad.wait(timeout=8)==0;evidence['invalidPreferenceFallback']=report('invalid')
 result=dict(status='PASS',checks=list(evidence),scope='Three isolated actual Windows clients used in succession with at most two room members, simulated MIDI CC/button input, muted mains, localhost application relay. Musical timestamp geometry is checked; no physical MIDI, listening, DAC or WAN claim.')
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
