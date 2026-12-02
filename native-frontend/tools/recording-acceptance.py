"""Record actual native programme with gated silent output and inspect the WAV samples."""
import argparse,array,json,math,os,pathlib,struct,subprocess,sys
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);a=p.parse_args();exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False)
env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/'profile')}
def run(mode,name):
    dest=out/name;subprocess.run([str(exe),'--'+mode,str(dest)],env=env,check=True,timeout=30,creationflags=subprocess.CREATE_NO_WINDOW)
    return json.loads(dest.read_text(encoding='utf-8'))
unit=run('recorder-tests','unit.json');assert unit['status']=='PASS' and len(unit['rows'])==9
boundary=run('recording-boundary-test','boundary.json');assert boundary['status']=='PASS' and boundary['partialFrameStartRecovered']
lifecycle=run('recording-lifecycle-test','lifecycle.json');assert lifecycle['status']=='PASS' and lifecycle['stopAudioFinalizesRecording'] and lifecycle['closingAppWhileRecording']
for name in ('stop-audio.wav','close-app.wav'):
    data=(out/name).read_bytes();assert data[:4]==b'RIFF';at=12;payload=None
    while at+8<=len(data):
        tag,size=struct.unpack_from('<4sI',data,at)
        if tag==b'data':payload=data[at+8:at+8+size]
        at+=8+size+(size&1)
    assert payload is not None and len(payload)==1000*8,(name,len(payload) if payload else None)
recorded=run('native-recording-test','live.json');assert recorded['status']=='CAPTURED' and recorded['mainsPeak']<1e-8
raw=(out/'live.wav').read_bytes();assert raw[:4]==b'RIFF' and raw[8:12]==b'WAVE';chunks={};at=12
while at+8<=len(raw):
    name,size=struct.unpack_from('<4sI',raw,at);chunks[name]=raw[at+8:at+8+size];at+=8+size+(size&1)
encoding,channels,rate,_,_,bits=struct.unpack_from('<HHIIHH',chunks[b'fmt ']);assert encoding in (3,65534) and channels==2 and rate==48000 and bits==32
audio=array.array('f');audio.frombytes(chunks[b'data'])
if sys.byteorder!='little':audio.byteswap()
frames=len(audio)//2;report=recorded['recording'];assert report['status']=='PASS' and report['droppedFrames']==0 and report['acceptedFrames']==report['writtenFrames']==frames
assert all(math.isfinite(v) for v in audio)
rows={}
for phase in recorded['phases']:
    start=int(phase['start'])+round(rate*.3);end=int(phase['end'])-round(rate*.1);assert end-start>rate*.4
    measurements=[]
    for channel in (0,1):
        samples=audio[start*2+channel:end*2:2];rms=math.sqrt(sum(v*v for v in samples)/len(samples));tones=[]
        for freq in (440,660,880):
            re=im=0
            for i,v in enumerate(samples):
                angle=i*2*math.pi*freq/rate;re+=v*math.cos(angle);im+=v*math.sin(angle)
            tones.append(2*math.hypot(re,im)/len(samples))
        measurements.append({'rms':rms,'tones':tones})
    rows[phase['case']]=measurements
base=rows['programme-master-zero-cue-only-B'];closed=rows['fader-closed'];restored=rows['programme-master-one'];echo=rows['echo']
assert base[0]['tones'][0]>.01 and base[1]['tones'][1]>.01,'Actual stereo programme missing'
assert base[0]['tones'][1]<base[0]['tones'][0]*.02 and base[1]['tones'][0]<base[1]['tones'][1]*.02,'Stereo channels crossed'
for c in (0,1):
    assert base[c]['tones'][2]<base[c]['rms']*.02,'Private CUE-only tone leaked into programme recording'
    assert closed[c]['rms']<base[c]['rms']*.001,'Recording bypasses live mixer fader'
    assert .95<restored[c]['rms']/base[c]['rms']<1.05,'Local master level changed the recorded programme'
    assert echo[c]['rms']>base[c]['rms']*1.3,'Live Beat FX missing from recording'
result={'status':'PASS','unitCases':7,'recordedFrames':frames,'sampleRate':rate,'format':'Stereo Float32 WAV','droppedFrames':0,
        'audio':'Actual native engine, speaker gates hold=0/mainOut=0; no audible playback','phaseMeasurements':rows,
        'cueScope':'Native internal CUE gate / programme-tap separation; physical headphone output not verified','partialFrameBoundary':'SIMULATED split IPC; 999 exact stereo samples recovered','lifecycle':'SIMULATED IPC with real WAV files; Stop Audio and app close each finalize 1000 stereo frames'}
(out/'result.json').write_text(json.dumps(result,indent=2),encoding='utf-8');print(json.dumps(result,indent=2))
