"""Exercise gestures and measure real native timeline/audio with silent output gates.

NumPy is a test dependency, not a runtime dependency. The held-scratch test
reports the engine's constant sample separately from AC silence.
"""
import argparse,json,os,pathlib,struct,subprocess
import numpy as np

p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path)
a=p.parse_args();exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False)
env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/'profile')}
def run(mode,name):
    dest=out/name
    subprocess.run([str(exe),'--'+mode,str(dest)],env=env,check=True,timeout=40,creationflags=subprocess.CREATE_NO_WINDOW)
    return json.loads(dest.read_text(encoding='utf-8'))

units=run('gesture-tests','unit.json');assert units['status']=='PASS' and len(units['rows'])==8
ui=run('deck-gestures-test','ui.json');assert ui['status']=='PASS' and ui['simulation']
for field in ('scrubWithoutSeeks','scrubRelease','gridDragLiveWithoutTransport','gridGestureUndo','manualLoop','reloopRetainsBounds','loopBoundaryDragWithoutSeeks','variableGridJump','gridSavesCoalesced'):assert ui[field],field
midi=run('midi-router-test','midi.json');assert midi['status']=='PASS' and len(midi['rows'])==16 and all(row['status']=='PASS' for row in midi['rows'])
capture=run('native-gestures-audio-test','audio.json')
assert capture['status']=='CAPTURED' and not capture['simulation'] and not capture['audiblePlayback'] and capture['mainsPeak']<1e-8
raw=(out/'audio.wav').read_bytes();assert raw[:4]==b'RIFF' and raw[8:12]==b'WAVE';at=12;parts={}
while at+8<=len(raw):
    key,size=struct.unpack_from('<4sI',raw,at);parts[key]=raw[at+8:at+8+size];at+=8+size+(size&1)
encoding,channels,rate,_,_,bits=struct.unpack_from('<HHIIHH',parts[b'fmt '])
assert encoding in (3,65534) and channels==2 and rate==48000 and bits==32
audio=np.frombuffer(parts[b'data'],dtype='<f4').reshape(-1,channels);assert np.isfinite(audio).all()
recording=capture['recording'];assert recording['status']=='PASS' and recording['droppedFrames']==0 and recording['acceptedFrames']==recording['writtenFrames']==len(audio)
rows={}
for phase in capture['rows']:
    samples=audio[int(phase['start'])+round(rate*.35):int(phase['end'])-round(rate*.1)].astype(np.float64)
    assert len(samples)>rate*.4
    values=[]
    for channel in (0,1):
        s=samples[:,channel];dc=float(s.mean());ac=s-dc;nfft=1<<((len(s)-1).bit_length()+2)
        spectrum=np.abs(np.fft.rfft(ac*np.hanning(len(s)),nfft));freq=np.fft.rfftfreq(nfft,1/rate);selected=(freq>=100)&(freq<1500)
        values.append({'rms':float(np.sqrt(np.mean(s*s))),'dc':dc,'acRms':float(np.sqrt(np.mean(ac*ac))),
                       'frequencyHz':float(freq[selected][np.argmax(spectrum[selected])]) if np.max(spectrum)>1e-8 else None})
    rows[phase['case']]={'timelineRate':phase['timelineRate'],'transportCommands':phase['transportCommands'],'channels':values}
assert len(rows)==10
for name in ('normal','release','scratch-resume'):assert abs(rows[name]['timelineRate']-1)<.015,name
assert 1.015<rows['nudge-plus']['timelineRate']<1.09
assert .91<rows['nudge-minus']['timelineRate']<.985
assert 1.015<rows['master-tempo-nudge']['timelineRate']<1.09
for name in ('scratch-reverse','paused-scratch'):assert abs(rows[name]['timelineRate']+1)<.02,name
for name in ('scratch-hold','paused-release'):assert abs(rows[name]['timelineRate'])<1e-5,name
for name,row in rows.items():assert row['transportCommands']==(2 if name in ('paused-scratch','paused-release') else 1),name
qualityIssues=[]
for c,baseHz in enumerate((440,660)):
    for name in ('normal','release','scratch-reverse','scratch-resume','master-tempo-nudge','paused-scratch'):
        value=rows[name]['channels'][c];assert value['acRms']>.01,(name,c,value)
        if abs(value['frequencyHz']-baseHz)>=4:qualityIssues.append({'case':name,'channel':c,'expectedHz':baseHz,'measuredHz':value['frequencyHz'],'toleranceHz':4})
    assert rows['nudge-plus']['channels'][c]['frequencyHz']>baseHz*1.02
    assert rows['nudge-minus']['channels'][c]['frequencyHz']<baseHz*.98
    assert rows['scratch-hold']['channels'][c]['acRms']<1e-7
    assert rows['paused-release']['channels'][c]['rms']<1e-7
result={'status':'PARTIAL' if qualityIssues else 'PASS','gestureBehavior':'PASS','pitchQualityIssues':qualityIssues,'unitCases':8,'midiCases':len(midi['rows']),'uiScope':'SIMULATED engine, actual component gesture handlers',
        'audioScope':'Actual native engine programme and native position timestamps; silent speaker gates hold=0/mainOut=0; no physical controller input',
        'recordedFrames':len(audio),'droppedFrames':0,'rows':rows,
        'knownLimitation':'Held scratch can retain a constant non-zero sample (DC). AC is zero; this is not digital silence. Preserved native behavior; no engine or recorder filter change.'}
(out/'result.json').write_text(json.dumps(result,indent=2),encoding='utf-8');print(json.dumps(result,indent=2))
raise SystemExit(2 if qualityIssues else 0)
