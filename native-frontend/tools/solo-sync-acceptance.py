"""Real Offline Solo controls and native audio, with no room service/helper."""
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
 for i,bpm in enumerate((120.,126.,120.)):
  cmd(dict(t='load',deck=i,source=str(source),preparation={**prepared,'bpm':bpm}));wait(lambda:deck(i)['ready']);cmd(dict(t='seek',deck=i,position=5.+i*.13))
 for i in range(4):cmd(dict(t='ui-control',path='ch'+str(i)+'.fader',value=.55 if i<2 else 0.))
 midi(0,'master');wait(lambda:deck(0)['tempoMaster']);cmd(dict(t='play',deck=0));wait(lambda:deck(0)['nativePlaying'])
 midi(1,'sync');wait(lambda:deck()['syncOn'] and abs(deck()['rate']-120/126)<1e-8);capture('stoppedSyncMidi')
 midi(0,'sync',True);wait(lambda:deck(2)['syncOn'] and not deck(0)['syncOn']);capture('bankedSyncMidi')
 cmd(dict(t='play',deck=1));wait(lambda:deck()['nativePlaying']);sample('alignedStart')
 cmd(dict(t='rate',deck=0,value=1.1));wait(lambda:abs(deck()['rate']-132/126)<1e-8);sample('tempoFollow')
 # Move B off phase, then disable/re-enable through actual MIDI controls.
 cmd(dict(t='seek',deck=1,position=deck()['position']+.17));time.sleep(.2);midi(1,'sync');wait(lambda:not deck()['syncOn']);midi(1,'sync');wait(lambda:deck()['syncOn'] and deck()['localTransport']['slide']==1)
 r=report();assert abs(r['decks'][1]['rate']-r['decks'][1]['pitchValue'])>.001;assert abs(r['decks'][1]['nominalRate']-132/126)<1e-8 and abs(r['decks'][1]['pitchValue']-132/126)<.0000051;capture('nominalPitchDuringCorrection')
 cmd(dict(t='rate',deck=0,value=1.2));wait(lambda:abs(deck()['nominalRate']-144/126)<1e-8 and deck()['localTransport']['slide']==2);sample('pendingCorrectionRebuilt')
 cmd(dict(t='rate',deck=1,value=1.04));wait(lambda:not deck()['syncOn'] and abs(deck()['rate']-1.04)<1e-8);capture('manualPitchDisablesSync')
 midi(1,'sync');wait(lambda:deck()['localTransport']['slide']==2);sample('realignAfterManualPitch')
 # A physical hand must not be released later by an obsolete correction tail.
 cmd(dict(t='seek',deck=1,position=deck()['position']+.18));time.sleep(.2);midi(1,'sync');wait(lambda:not deck()['syncOn']);midi(1,'sync');wait(lambda:deck()['localTransport']['slide']==1);cmd(dict(t='jog-input',deck=1,hand=0.,scratch=True,held=True));wait(lambda:deck()['nativeJogging']);time.sleep(.2);point=deck()['rawPosition'];time.sleep(1.3);assert deck()['nativeJogging'] and abs(deck()['rawPosition']-point)<.02 and abs(deck()['pitchValue']-144/126)<.0000051;capture('jogRetiresPendingCorrection');cmd(dict(t='jog-release',deck=1));wait(lambda:not deck()['nativeJogging']);time.sleep(.25)
 midi(1,'sync');wait(lambda:not deck()['syncOn']);midi(1,'sync');wait(lambda:deck()['localTransport']['slide']==2);sample('alignmentAfterJog')
 # Pause/reload during a correction must retain nominal pitch and retire its tail.
 cmd(dict(t='seek',deck=1,position=deck()['position']+.18));time.sleep(.2);midi(1,'sync');wait(lambda:not deck()['syncOn']);midi(1,'sync');wait(lambda:deck()['localTransport']['slide']==1);cmd(dict(t='play',deck=1));wait(lambda:not deck()['playing'] and abs(deck()['rate']-144/126)<1e-8);cmd(dict(t='unload',deck=1));wait(lambda:not deck()['ready']);cmd(dict(t='load',deck=1,source=str(source),preparation={**prepared,'bpm':126.}));wait(lambda:deck()['ready']);time.sleep(1.2);assert not deck()['playing'] and not deck()['nativePlaying'] and abs(deck()['pitchValue']-144/126)<.0000051;capture('pauseReloadRetiresCorrection');cmd(dict(t='seek',deck=1,position=5.13));cmd(dict(t='play',deck=1));wait(lambda:deck()['nativePlaying']);sample('syncAfterReload')
 midi(1,'master');wait(lambda:deck()['tempoMaster'] and not deck(0)['tempoMaster']);midi(0,'master',True);wait(lambda:deck(2)['tempoMaster'] and not deck()['tempoMaster']);capture('bankedMasterMidi')
 midi(0,'master');wait(lambda:deck(0)['tempoMaster']);cmd(dict(t='play',deck=0));wait(lambda:not deck(0)['playing'] and deck()['tempoMaster']);capture('automaticMasterSuccession')
 for _ in range(2):
  cmd(dict(t='begin-capture'));time.sleep(.2);cmd(dict(t='finish-capture'));wait(lambda:report()['capturedAudio'] and report()['capturedAudio']['rms']>1e-4)
 capture('programmeAudio')
 cmd(dict(t='unload',deck=2));wait(lambda:not deck(2)['ready'] and deck(2)['syncOn'] and deck(2)['syncEnabled']);midi(0,'sync',True);wait(lambda:not deck(2)['syncOn']);cmd(dict(t='load',deck=2,source=str(source),preparation=prepared));wait(lambda:deck(2)['ready']);assert not deck(2)['syncOn'] and not deck(2)['playing'];capture('unloadedSyncCanBeDisabled')
 cmd(dict(t='restart-audio'));wait(lambda:not report()['audioReady']);wait(lambda:report()['audioReady'] and all(deck(i)['ready'] for i in range(3)));assert not any(deck(i)['playing'] for i in range(3));capture('audioRestartClearsOldSchedule')
 cmd(dict(t='play',deck=0));wait(lambda:deck(0)['nativePlaying']);cmd(dict(t='play',deck=1));wait(lambda:deck()['nativePlaying']);sample('syncAfterAudioRestart')
 assert proc.wait(timeout=50)==0;r=report();assert not r['errors'] and r['mainsPeak']==0,r['errors'];assert r['session']['networkProcessId']==0 and not r['session']['networkWorkerRunning'] and r['session']['phase']=='offline';assert not r['sharedTracksEnabled'] and r['recordingReport']['droppedFrames']==0
 result=dict(status='PASS',scope='One actual native engine, actual SYNC/master/PLAY/tempo controls and simulated MIDI packets through the real router; Offline Solo, no room/helper, muted hardware mains',checks=list(evidence),maximumSettledNativeBeatPhaseError=max(max(evidence[k]['errors']) for k in ('alignedStart','tempoFollow','pendingCorrectionRebuilt','realignAfterManualPitch','syncAfterAudioRestart')),physicalListeningTested=False,physicalMIDITested=False)
 (out/'result.json').write_text(json.dumps(result,indent=2));print(json.dumps(result,indent=2))
except Exception as e:
 (out/'result.json').write_text(json.dumps(dict(status='FAIL',error=str(e)),indent=2));raise
finally:
 (out/'events.json').write_text(json.dumps(evidence,indent=2))
 if proc.poll() is None:proc.kill();proc.wait(timeout=5)
