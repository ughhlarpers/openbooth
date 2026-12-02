"""Stereo pitch and held-sample characterization through actual native output.

Retains strict per-channel pitch limits; PARTIAL is never promoted to PASS.
"""
import argparse,json,math,os,pathlib,subprocess,time,wave
import numpy as np

p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);a=p.parse_args()
exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);commands=[];rows={};issues=[];events={}
source=out/'stereo.wav';t=np.arange(24000)/24000
cycle=np.stack([np.sin(2*np.pi*440*t),np.sin(2*np.pi*660*t)],axis=1)*12000
with wave.open(str(source),'wb') as f:f.setnchannels(2);f.setsampwidth(2);f.setframerate(24000);f.writeframes(np.tile(cycle.astype('<i2'),(60,1)).tobytes())
config=out/'config.json';config.write_text(json.dumps(dict(offlineSolo=True,sharedTracks=True,durationMs=45000)))
proc=subprocess.Popen([str(exe),'--shared-mixer-probe',str(config),str(out/'a.json')],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/'profile')},creationflags=subprocess.CREATE_NO_WINDOW)
def report():
 end=time.monotonic()+2
 while True:
  try:return json.loads((out/'a.json').read_text(encoding='utf-8'))
  except (OSError,ValueError):
   if time.monotonic()>end:raise
   time.sleep(.005)
def wait(test,label):
 end=time.monotonic()+12
 while time.monotonic()<end:
  try:
   v=test()
   if v:return v
  except (OSError,ValueError,KeyError,TypeError):pass
  time.sleep(.025)
 raise AssertionError('Timed out: '+label)
def command(data):
 commands.append(dict(id=len(commands)+1,command=data));temporary=out/'commands.tmp';temporary.write_text(json.dumps(commands));os.replace(temporary,out/'a.commands.json');wait(lambda:report()['commandId']>=len(commands),'command acknowledgement')
def capture(label,expected=None,silence=False):
 start=report()['recordingReport']['acceptedFrames'];time.sleep(.8);end=report()['recordingReport']['acceptedFrames'];assert end-start>24000
 rows[label]=dict(start=start,end=end,expected=expected,silence=silence);events[label]=report();print('Recorded stereo window',label,start,end,flush=True)
def analyse():
 import struct
 data=(out/'a.wav').read_bytes();at=12;chunks={}
 while at+8<=len(data):
  key,size=struct.unpack_from('<4sI',data,at);chunks[key]=data[at+8:at+8+size];at+=8+size+(size&1)
 encoding,channels,rate,_,_,bits=struct.unpack_from('<HHIIHH',chunks[b'fmt ']);assert encoding in [3,65534] and channels==2 and rate==48000 and bits==32
 audio=np.frombuffer(chunks[b'data'],dtype='<f4').reshape(-1,2);assert np.isfinite(audio).all();rr=report()['recordingReport'];assert rr['acceptedFrames']==rr['writtenFrames']==len(audio)
 for label,row in rows.items():
  samples=audio[row['start']:row['end']].astype(np.float64);assert len(samples)>24000
  (out/(label+'.f32')).write_bytes(samples.astype('<f4').tobytes());measured=[]
  for i in range(2):
   x=samples[:,i];dc=float(x.mean());ac=x-dc;nfft=1<<((len(x)-1).bit_length()+2);spectrum=np.abs(np.fft.rfft(ac*np.hanning(len(x)),nfft));frequencies=np.fft.rfftfreq(nfft,1/rate);band=(frequencies>100)&(frequencies<1200);peak=float(frequencies[band][np.argmax(spectrum[band])]) if np.max(spectrum)>1e-8 else None
   value=dict(dc=dc,rms=float(np.sqrt(np.mean(x*x))),acRms=float(np.sqrt(np.mean(ac*ac))),frequencyHz=peak);measured.append(value)
   if row['expected'] is not None and (peak is None or abs(peak-row['expected'][i])>=4):issues.append(dict(case=label,channel=i,expectedHz=row['expected'][i],measuredHz=peak,toleranceHz=4))
   if row['silence'] and value['rms']>1e-7:issues.append(dict(case=label,channel=i,issue='Held sample is not digital silence',rms=value['rms'],dc=value['dc']))
  row['channels']=measured;row['frames']=len(samples);print(label,json.dumps(measured),flush=True)
try:
 wait(lambda:report()['audioReady'] and report()['recording'],'muted output')
 prepared=dict(prepared=True,bpm=120.,firstBeatSec=0.,key='8A',variable=False,beats=[],threeBand='Hjxa'*100,rgb='',hotCues=[])
 command(dict(t='load',deck=0,source=str(source),preparation=prepared));wait(lambda:report()['decks'][0]['ready'],'deck upload');command(dict(t='performance-ui',action='open'));command(dict(t='quantize',deck=0,on=False));command(dict(t='master-tempo',deck=0,on=False));command(dict(t='play',deck=0));time.sleep(.8);capture('normal',(440,660))
 command(dict(t='rate',deck=0,value=1.2));time.sleep(1.);capture('pitchWithoutMasterTempo',(528,792))
 command(dict(t='master-tempo',deck=0,on=True));time.sleep(2.);capture('masterTempoFast',(440,660))
 command(dict(t='rate',deck=0,value=.8));time.sleep(2.);capture('masterTempoSlow',(440,660))
 command(dict(t='rate',deck=0,value=1.));time.sleep(1.);command(dict(t='nudge',deck=0,direction=1,down=True));time.sleep(.35);capture('masterTempoNudgeEarly',(440,660));time.sleep(1.);capture('masterTempoNudgeSettled',(440,660));command(dict(t='nudge',deck=0,direction=1,down=False));time.sleep(1.);capture('afterNudge',(440,660))
 command(dict(t='jog-input',deck=0,hand=0.,scratch=True,held=True));time.sleep(.5);capture('stationaryScratch',silence=True);command(dict(t='jog-release',deck=0));time.sleep(1.);capture('afterScratch',(440,660))
 assert not report()['errors'] and report()['mainsPeak']==0
 assert proc.wait(timeout=50)==0
 final=report();assert final['recordingReport']['status']=='PASS' and final['recordingReport']['droppedFrames']==0
 analyse()
 health=events['masterTempoFast']['performance']['audio']['engineHealth'];assert health['decks'][0]['studioActive'] is True and health['studioTransitions']>=1
 status='PARTIAL' if issues else 'PASS';(out/'result.json').write_text(json.dumps(dict(status=status,rows=rows,qualityIssues=issues,nativeHealthObserved=health,dataSource='Finalized stereo programme WAV; accepted-frame intervals',channels=2,sampleRate=48000,scope='Actual native engine, isolated Solo profile, synthetic independent 440/660 Hz stereo tones, hardware mains muted; strict 4 Hz peak tolerance. Not listening/WAN/private-CUE or general musical-quality proof.'),indent=2));print(status,flush=True)
except Exception as error:
 (out/'result.json').write_text(json.dumps(dict(status='FAIL',error=str(error),qualityIssues=issues),indent=2));raise
finally:
 (out/'events.json').write_text(json.dumps(events,indent=2))
 if proc.poll() is None:proc.kill();proc.wait(timeout=5)
raise SystemExit(2 if issues else 0)
