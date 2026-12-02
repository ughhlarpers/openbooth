"""Audio panel lifecycle and existing controls, on an isolated muted native engine."""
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

def ui(action):
 command('audio-ui',action=action);wait(lambda:report()['commandId']>=len(commands))
def panel():return report()['audioPanel']
try:
 config=out/'client.config.json';config.write_text(json.dumps(dict(offlineSolo=True,sharedTracks=True,deferAudio=True,durationMs=22000)));client=subprocess.Popen([str(exe),'--shared-mixer-probe',str(config),str(out/'client.json')],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/'profile')},creationflags=subprocess.CREATE_NO_WINDOW)
 wait(lambda:report().get('decks'));assert not report()['audioReady'] and not report()['deviceInToolbar'];ui('snapshot');wait(lambda:(out/'client-audio.png').exists());assert report()['audioPanelVisible'] and panel()['polling'] and panel()['contained'];assert panel()['deviceEnabled'] and panel()['routingEnabled'] and panel()['button']=='Enable audio';shutil.copyfile(out/'client-audio.png',out/'audio-off.png');capture('OffPanelContained')
 ui('close');assert not report()['audioPanelVisible'] and not panel()['polling'] and not report()['audioReady'];capture('CloseStopsPollingWithoutOpeningAudio')
 ui('scan');wait(lambda:panel()['refreshEnabled']);assert panel()['device']=='Default system output' and not report()['audioReady'];capture('ReadOnlyRefreshPreservesDefaultChoice')
 load();command('ui-control',path='ch0.fader',value=.65);command('play',deck=0);wait(lambda:deck()['playing'] and deck()['nativePlaying'] and report()['audioReady']);ui('snapshot');assert not panel()['deviceEnabled'] and not panel()['routingEnabled'] and not panel()['refreshEnabled'] and panel()['button']=='Disable audio';assert (out/'client-audio.png').read_bytes().count(b'\x89PNG\r\n\x1a\n')==1;shutil.copyfile(out/'client-audio.png',out/'audio-ready.png');capture('RunningOutputLocksDeviceChanges')
 ui('close');assert not panel()['polling'] and deck()['playing'] and report()['recording'];programme('ClosingPanelKeepsProgramme',False)
 for _ in range(3):ui('show');ui('close');assert deck()['playing'] and not panel()['polling']
 capture('RepeatedOpenCloseKeepsTransport')
 ui('toggle');wait(lambda:not report()['audioReady'] and not report()['recording']);assert panel()['deviceEnabled'] and panel()['routingEnabled'] and panel()['button']=='Enable audio';capture('ExplicitDisableKeepsControlsUsable')
 ui('toggle');wait(lambda:report()['audioReady'] and deck()['ready']);assert not deck()['playing'];programme('EnableAloneDoesNotReplayOldIntent',True);command('play',deck=0);wait(lambda:deck()['playing']);ui('close');programme('PlayAfterEnableUsesExistingOutput',False)
 command('cursor-snapshot');wait(lambda:(out/'client-cursor.png').exists());assert not report()['deviceInToolbar'];capture('PerformanceToolbarClean')
 assert client.wait(timeout=25)==0;r=report();assert not r['errors'] and r['mainsPeak']==0 and r['recordingReport']['droppedFrames']==0
 (out/'events.json').write_text(json.dumps(events,indent=2));(out/'result.json').write_text(json.dumps(dict(status='PASS',checks=list(events),scope='Actual isolated Windows components and muted native engine. Read-only output enumeration, no device/routing changes, no listening/physical controller or foreground FPS claim.'),indent=2))
except Exception as e:
 (out/'events.json').write_text(json.dumps(events,indent=2));(out/'result.json').write_text(json.dumps(dict(status='FAIL',error=str(e)),indent=2));raise
finally:
 if client and client.poll() is None:client.kill();client.wait(timeout=5)
 try:
  folder=pathlib.Path(report()['temporaryDirectory'])
  if folder.is_dir() and not folder.is_symlink() and folder.name.startswith('SyzygyNative-') and folder.resolve().parent==pathlib.Path(tempfile.gettempdir()).resolve():shutil.rmtree(folder)
 except (OSError,KeyError,ValueError):pass
