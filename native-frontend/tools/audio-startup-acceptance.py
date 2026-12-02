"""First PLAY audio startup on isolated muted native engines; no manual audio action."""
import argparse,array,base64,hashlib,json,math,os,pathlib,shutil,subprocess,tempfile,time,wave
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);a=p.parse_args();exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);events={};commands=[];client=None
source=out/'startup.wav';samples=array.array('h')
for i in range(24000*12):samples.extend((int(10000*math.sin(2*math.pi*220*i/24000)),int(8000*math.sin(2*math.pi*330*i/24000))))
with wave.open(str(source),'wb') as f:f.setnchannels(2);f.setsampwidth(2);f.setframerate(24000);f.writeframes(samples.tobytes())
prepared=dict(prepared=True,bpm=120.,firstBeatSec=0.,key='6A',title='Startup acceptance',variable=False,beats=[],threeBand=base64.b64encode(bytes([30,60,90])*100).decode(),rgb='',hotCues=[])
def report():
 try:return json.loads((out/'client.json').read_text())
 except (OSError,json.JSONDecodeError):return {}
def wait(check,seconds=10):
 end=time.monotonic()+seconds
 while time.monotonic()<end:
  try:
   value=check()
   if value:return value
  except (KeyError,TypeError,IndexError):pass
  time.sleep(.02)
 raise AssertionError('Timed out waiting for startup state')
def batch(*items):
 for item in items:commands.append(dict(id=len(commands)+1,command=item))
 path=out/'client.commands.json';tmp=path.with_suffix('.tmp');tmp.write_text(json.dumps(commands));end=time.monotonic()+2
 while True:
  try:os.replace(tmp,path);return
  except PermissionError:
   if time.monotonic()>end:raise
   time.sleep(.01)
def command(t,**values):batch(dict(t=t,**values))
def deck(i=0):return report()['decks'][i]
def capture(label):events[label]=report()
def load(i=0):command('load',deck=i,source=str(source),preparation=prepared);wait(lambda:report()['commandId']>=len(commands) and deck(i)['identity']==hashlib.sha256(source.read_bytes()).hexdigest())
def programme(label,silent):
 command('begin-capture');time.sleep(.25);old=report()['nativeNowNs'];file=out/'client-capture.f32';stamp=file.stat().st_mtime_ns if file.exists() else 0;command('finish-capture',save=True);wait(lambda:file.exists() and file.stat().st_mtime_ns!=stamp and report()['nativeNowNs']>old and report().get('capturedAudio',{}).get('frames',0)>5000);data=report()['capturedAudio'];assert file.stat().st_size==data['frames']*4;assert data['finite'] and (data['rms']==0 if silent else data['rms']>.02),(label,data);events[label]=data
try:
 config=out/'client.config.json';config.write_text(json.dumps(dict(offlineSolo=True,sharedTracks=True,deferAudio=True,durationMs=35000)));client=subprocess.Popen([str(exe),'--shared-mixer-probe',str(config),str(out/'client.json')],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/'profile')},creationflags=subprocess.CREATE_NO_WINDOW)
 wait(lambda:report().get('decks'));assert not report()['audioReady'];load();command('ui-control',path='ch0.fader',value=.65);capture('DecodedWithoutAudio')
 batch(dict(t='play',deck=0),dict(t='play',deck=0));wait(lambda:report()['audioReady'] and deck()['ready']);assert not deck()['playing'] and not deck()['startupPending'];programme('CancelledOpeningIsSilent',True)
 command('audio-stop');wait(lambda:not report()['audioReady']);command('audio-start-failure',on=True);command('play',deck=0);wait(lambda:'could not be opened' in report()['message']);assert not report()['audioReady'] and not deck()['playing'] and not deck()['startupPending'];capture('FailedOpenDoesNotRetainPlay')
 command('audio-start-failure',on=False);command('play',deck=0);wait(lambda:report()['audioReady'] and deck()['ready'] and deck()['playing'] and deck()['nativePlaying']);programme('ColdPlayHasProgramme',False);capture('FirstPlayStartsWithoutAudioButton')
 command('audio-stop');wait(lambda:not report()['audioReady']);batch(dict(t='play',deck=0),dict(t='unload',deck=0));wait(lambda:report()['audioReady'] and not deck()['identity']);assert not deck()['playing'] and not deck()['startupPending'];programme('UnloadRetiresStartup',True)
 load();wait(lambda:deck()['ready']);command('audio-stop');wait(lambda:not report()['audioReady']);batch(dict(t='play',deck=0),dict(t='seek',deck=0,position=2.));wait(lambda:report()['audioReady'] and deck()['ready']);assert not deck()['playing'] and not deck()['startupPending'];programme('SeekRetiresStartup',True)
 command('audio-stop');wait(lambda:not report()['audioReady']);batch(dict(t='play',deck=0),dict(t='cue-button',deck=0,held=True),dict(t='cue-button',deck=0,held=False));wait(lambda:report()['audioReady'] and deck()['ready']);assert not deck()['playing'] and not deck()['startupPending'];programme('CUERetiresStartup',True)
 load();wait(lambda:deck()['ready']);command('audio-stop');wait(lambda:not report()['audioReady']);batch(dict(t='play',deck=0),dict(t='load',deck=0,source=str(source),preparation=prepared));wait(lambda:report()['audioReady'] and deck()['ready']);assert not deck()['playing'] and not deck()['startupPending'];programme('ReplacementDoesNotAutoPlay',True)
 command('audio-stop');wait(lambda:not report()['audioReady']);load(1);command('ui-control',path='ch1.fader',value=.25);batch(dict(t='play',deck=0),dict(t='play',deck=1));wait(lambda:all(deck(i)['ready'] and deck(i)['playing'] and deck(i)['nativePlaying'] for i in [0,1]));programme('TwoPlayRequestsShareOneOutput',False);capture('IndependentPendingDecks')
 command('audio-stop');wait(lambda:not report()['audioReady']);batch(dict(t='play',deck=0),dict(t='audio-stop'));time.sleep(.35);assert not report()['audioReady'] and not any(d['startupPending'] or d['playing'] for d in report()['decks']);capture('ExplicitStopRetiresAllRequests')
 assert client.wait(timeout=40)==0;r=report();assert not r['errors'] and r['mainsPeak']==0 and r['recordingReport']['droppedFrames']==0,r
 (out/'events.json').write_text(json.dumps(events,indent=2));(out/'result.json').write_text(json.dumps(dict(status='PASS',checks=list(events),scope='Actual isolated Windows app with muted native output. First PLAY, cancellation/failure/retry, generation replacement, multiple decks and programme samples. No audible/listening/hardware routing claim.'),indent=2))
except Exception as e:
 (out/'events.json').write_text(json.dumps(events,indent=2));(out/'result.json').write_text(json.dumps(dict(status='FAIL',error=str(e)),indent=2));raise
finally:
 if client and client.poll() is None:client.kill();client.wait(timeout=5)
 try:
  folder=pathlib.Path(report()['temporaryDirectory'])
  if folder.is_dir() and not folder.is_symlink() and folder.name.startswith('SyzygyNative-') and folder.resolve().parent==pathlib.Path(tempfile.gettempdir()).resolve():shutil.rmtree(folder)
 except (OSError,KeyError,ValueError):pass
