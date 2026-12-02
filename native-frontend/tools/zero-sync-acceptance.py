"""Actual native SYNC launch at the zero file boundary; muted hardware mains."""
import argparse,array,base64,json,math,os,pathlib,subprocess,time,wave
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);a=p.parse_args();exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False)
source=out/'solo-tone.wav';samples=array.array('h')
for i in range(24000*90):
 t=i/24000;v=int(13000*(.5*math.sin(2*math.pi*220*t)+.3*math.sin(2*math.pi*1000*t)));samples.extend((v,int(v*.8)))
with wave.open(str(source),'wb') as f:f.setnchannels(2);f.setsampwidth(2);f.setframerate(24000);f.writeframes(samples.tobytes())
prepared=dict(prepared=True,bpm=120.,firstBeatSec=0.,key='6A',title='Solo SYNC acceptance',variable=False,beats=[],threeBand=base64.b64encode(bytes([30,60,90])*100).decode(),rgb='',hotCues=[])
config=out/'config.json';config.write_text(json.dumps(dict(offlineSolo=True,sharedTracks=True,durationMs=45000)));commands=[];evidence={}
proc=subprocess.Popen([str(exe),'--shared-mixer-probe',str(config),str(out/'app.json')],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/'profile')},creationflags=subprocess.CREATE_NO_WINDOW)
def report():
 end=time.monotonic()+2
 while True:
  try:return json.loads((out/'app.json').read_text(encoding='utf-8'))
  except (OSError,ValueError):
   if time.monotonic()>end:raise
   time.sleep(.005)
def deck(i=1):return report()['decks'][i]
def wait(pred,seconds=8):
 end=time.monotonic()+seconds
 while time.monotonic()<end:
  try:
   if pred():return
  except (OSError,ValueError,KeyError,TypeError):pass
  time.sleep(.015)
 raise AssertionError('Timed out waiting for Offline Solo')
def cmd(c):
 commands.append(dict(id=len(commands)+1,command=c));tmp=out/'commands.tmp';tmp.write_text(json.dumps(commands));end=time.monotonic()+2
 while True:
  try:os.replace(tmp,out/'app.commands.json');return
  except PermissionError:
   if time.monotonic()>end:raise
   time.sleep(.005)
def capture(name):evidence[name]=report()
def midi(deck,key,upper=False):cmd(dict(t='midi-button',target='d'+str(deck)+'@cdj-3000x:'+key,upperBank=upper))
def phase(r):
 points=[]
 for d in r['decks'][:2]:points.append((d['rawPosition']+(r['nativeNowNs']-d['rawHostNs'])*1e-9*d['rate']-d['gridOrigin'])*d['gridBpm']/60)
 return abs((points[0]-points[1]+.5)%1-.5)
def sample(name):
 time.sleep(.45);rows=[]
 for _ in range(12):rows.append(phase(report()));time.sleep(.025)
 evidence[name]=dict(errors=rows,report=report());assert max(rows)<.03,rows
try:
 wait(lambda:report()['audioReady'] and report()['recording'])
 for i,bpm in enumerate((120.,126.)):
  cmd(dict(t='load',deck=i,source=str(source),preparation={**prepared,'bpm':bpm}));wait(lambda:deck(i)['ready'] and deck(i)['syncEnabled'])
 midi(1,'sync');wait(lambda:deck()['syncOn']);cmd(dict(t='seek',deck=0,position=5.35));cmd(dict(t='play',deck=0));wait(lambda:deck(0)['nativePlaying'])
 # Publish both real controls in one probe tick: leader phase 3/4, follower at
 # cue zero. This deterministically exercises the negative-start boundary.
 for c in (dict(t='seek',deck=0,position=5.375),dict(t='play',deck=1)):commands.append(dict(id=len(commands)+1,command=c))
 tmp=out/'commands.tmp';tmp.write_text(json.dumps(commands));os.replace(tmp,out/'app.commands.json')
 wait(lambda:deck()['nativePlaying']);sample('zeroCueAlignedStart')
 assert deck()['localTransport']['pos']==0, 'Boundary adapter was not exercised';capture('boundaryStart')
 cmd(dict(t='play',deck=1));wait(lambda:not deck()['playing']);cmd(dict(t='play',deck=0));wait(lambda:not deck(0)['playing'])
 for i,bpm in enumerate((40.,42.)):
  cmd(dict(t='load',deck=i,source=str(source),preparation={**prepared,'bpm':bpm}));wait(lambda:deck(i)['ready'] and abs(deck(i)['gridBpm']-bpm)<1e-8)
 cmd(dict(t='play',deck=0));wait(lambda:deck(0)['nativePlaying'])
 for c in (dict(t='seek',deck=0,position=5.625),dict(t='play',deck=1)):commands.append(dict(id=len(commands)+1,command=c))
 tmp=out/'commands.tmp';tmp.write_text(json.dumps(commands));os.replace(tmp,out/'app.commands.json')
 wait(lambda:deck()['queuedStart'] and deck()['playText']=='QUEUED');capture('queuedBoundaryStart');cmd(dict(t='play',deck=1));wait(lambda:not deck()['queuedStart'] and not deck()['playing']);time.sleep(.65);assert not deck()['nativePlaying'] and deck()['localPending'] is None and deck()['playText']=='PLAY';capture('queuedBoundaryCancelled')
 result=dict(status='PASS',maximumSettledNativeBeatPhaseError=max(evidence['zeroCueAlignedStart']['errors']),scope='Actual Offline Solo controls and native render feedback at cue zero; muted mains; no room/helper or physical listening',events=evidence);(out/'result.json').write_text(json.dumps(result,indent=2));print('PASS zero-boundary SYNC')
except Exception as e:
 (out/'result.json').write_text(json.dumps(dict(status='FAIL',error=str(e),events=evidence),indent=2));raise
finally:
 if proc.poll() is None:proc.kill();proc.wait(timeout=5)
 import shutil,tempfile
 try:
  folder=pathlib.Path(report()['temporaryDirectory'])
  if folder.is_dir() and not folder.is_symlink() and folder.name.startswith('SyzygyNative-') and folder.resolve().parent==pathlib.Path(tempfile.gettempdir()).resolve():shutil.rmtree(folder)
 except (OSError,ValueError,KeyError):pass

