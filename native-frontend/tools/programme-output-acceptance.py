"""Actual native programme feed / installed FFmpeg / private owned loopback."""
import argparse
import hashlib
import http.client
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import time
import urllib.parse

p=argparse.ArgumentParser(description=__doc__)
p.add_argument('--exe',type=Path,required=True)
p.add_argument('--out',type=Path,required=True)
p.add_argument('--ffmpeg',type=Path)
a=p.parse_args()
exe=a.exe.resolve(strict=True)
ffmpeg=a.ffmpeg or Path(shutil.which('ffmpeg') or '')
if not ffmpeg.is_file():raise SystemExit('Supply an installed FFmpeg for real decoder validation')
out=a.out.resolve();out.mkdir(parents=True,exist_ok=False)
sha=lambda p:hashlib.sha256(p.read_bytes()).hexdigest()
runtime={f.relative_to(exe.parent).as_posix():sha(f) for f in exe.parent.rglob('*') if f.is_file()}
commands=[];checks=[];app=None;decoder=None
result={'status':'FAIL','scope':'Actual native app/tap consumers and loopback HTTP with real FFmpeg; simulated source, no audio/MIDI device or WAN',
        'runtimeFiles':runtime,'checks':checks,'ffmpeg':str(ffmpeg.resolve()),'ffmpegSHA256':sha(ffmpeg)}

def report():
    end=time.monotonic()+1
    while True:
        try:
            data=json.loads((out/'app.json').read_text(encoding='utf-8'))
            if not isinstance(data,dict) or 'programmeOutput' not in data:raise ValueError('Incomplete native report')
            return data
        except (OSError,ValueError):
            if time.monotonic()>end:raise
            time.sleep(.005)

def stream():return report()['programmeOutput']

def wait(test,label,seconds=8):
    end=time.monotonic()+seconds
    while time.monotonic()<end:
        try:
            if test():return
        except (OSError,KeyError,ValueError):pass
        time.sleep(.02)
    raise RuntimeError('Timed out: '+label)

def command(action):
    commands.append({'id':len(commands)+1,'command':action})
    tmp=out/'app.commands.tmp';tmp.write_text(json.dumps(commands),encoding='utf-8')
    os.replace(tmp,out/'app.commands.json')
    wait(lambda:report()['commandId']>=len(commands),'command acknowledgment')

def output(action):command({'t':'programme-output','action':action})

def mark(name):
    checks.append(name);(out/(name+'.json')).write_text(json.dumps(report(),indent=2),encoding='utf-8');print('PASS',name,flush=True)

def connect(path=None,host=None):
    parts=urllib.parse.urlsplit(stream()['url']);assert parts.hostname=='127.0.0.1'
    connection=http.client.HTTPConnection(parts.hostname,parts.port,timeout=3)
    connection.request('GET',path or parts.path,headers={'Host':host or parts.netloc})
    return connection,connection.getresponse()

try:
    cfg=out/'config.json';cfg.write_text(json.dumps({'offlineSolo':True,'sharedTracks':True,'deviceFreeIpc':True,'durationMs':60000}),encoding='utf-8')
    app=subprocess.Popen([str(exe),'--shared-mixer-probe',str(cfg),str(out/'app.json')],
        env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/'profile')},creationflags=getattr(subprocess,'CREATE_NO_WINDOW',0))
    wait(lambda:report()['audioReady'] and report()['recording'],'native simulated source and recorder')
    assert not stream()['enabled']
    output('show');output('snapshot')
    assert report()['programmePanel']['contained'] and not report()['programmePanel']['copyEnabled']
    output('start');assert stream()['loopbackOnly'] and stream()['channels']==2
    assert report()['programmePanel']['copyEnabled']
    output('snapshot')
    output('close');assert not report()['programmePanel']['polling'] and stream()['enabled']
    for path,host in [('/wrong',None),(None,'example.invalid')]:
        connection,response=connect(path,host);assert response.status==404
        assert response.read()==b'';connection.close()
    mark('panel-and-loopback-request-boundaries')
    connection,response=connect();assert response.status==200;response.read(44)
    response.close();connection.close()
    wait(lambda:not stream()['connected'],'closed idle receiver releases its slot')
    mark('idle-receiver-disconnect-releases-slot')

    decoded=out/'decoded.f32';log=(out/'ffmpeg.log').open('wb')
    decoder=subprocess.Popen([str(ffmpeg),'-hide_banner','-loglevel','error','-probesize','32','-analyzeduration','0',
        '-i',stream()['url'],'-map','0:a:0','-c:a','pcm_f32le','-f','f32le',str(decoded)],
        stdout=subprocess.DEVNULL,stderr=log,creationflags=getattr(subprocess,'CREATE_NO_WINDOW',0))
    wait(lambda:stream()['connected'],'FFmpeg receiver connected')
    connection,response=connect();assert response.status==503;response.read();connection.close()
    command({'t':'monitor','field':'master','value':.13})
    command({'t':'monitor','field':'phones','value':.95})
    command({'t':'monitor','field':'mix','value':.9})
    command({'t':'monitor','field':'cue','deck':0,'on':True})
    assert report()['phonesLevel']==.95 and report()['phonesMix']==.9 and report()['privateCue'][0]
    command({'t':'fixture-tap'})
    wait(lambda:stream()['sentFrames']==1000 and report()['recordingReport']['acceptedFrames']==1000,'exact programme delivered')
    output('stop');decoder.wait(timeout=8);log.close()
    assert decoder.returncode==0,(out/'ffmpeg.log').read_text(errors='replace')
    expected=b''.join(struct.pack('<ff',.1*i/1000,-.2*i/1000) for i in range(1000))
    assert decoded.read_bytes()==expected,'Real decoder output differs from stereo programme or includes output-monitor markers'
    assert report()['recording'] and not stream()['enabled']
    command({'t':'fixture-tap'})
    wait(lambda:report()['recordingReport']['acceptedFrames']==2000,'recording independent of disabled feed')
    mark('ffmpeg-exact-stereo-recording-independent')

    output('start');connection,response=connect();assert response.status==200
    header=response.read(44);assert header[:4]==b'RIFF' and header[8:16]==b'WAVEfmt '
    assert struct.unpack_from('<HHI',header,20)==(3,2,48000)
    output('record-stop');wait(lambda:not report()['recordFinalizing'],'recording finalizes while feed runs')
    assert stream()['connected'] and report()['recordingReport']['writtenFrames']==2000
    command({'t':'fixture-tap'});assert response.read(8000)==expected
    mark('stream-independent-of-recording-stop')
    output('pressure');wait(lambda:stream()['status']=='FAIL','explicit bounded producer overflow')
    assert 'slow' in stream()['error'];assert response.read()==b'';connection.close()
    assert not report()['recording'] and report()['engineRunning']
    mark('receiver-pressure-isolated-from-audio')
    connection,response=connect();assert response.status==200
    response.read(44);command({'t':'fixture-tap'});assert response.read(8000)==expected
    assert stream()['status']=='PASS' and stream()['connected']
    response.close();connection.close()
    mark('same-link-reconnect-after-pressure')

    output('stop');output('start');connection,response=connect();assert response.status==200
    response.read(44);output('invalid');wait(lambda:'Invalid' in stream()['error'],'invalid sample fails only feed')
    assert response.read()==b'';connection.close();assert report()['engineRunning']
    mark('invalid-samples-rejected')
    output('stop');output('start');connection,response=connect();response.read(44)
    command({'t':'simulate-engine-failure'})
    wait(lambda:not stream()['enabled'] and 'interrupted' in stream()['error'],'real source interruption closes feed')
    response.read();connection.close();mark('source-interruption-not-silent-success')
    assert report()['engineSimulation'] and not report()['audioDeviceOpened']
    assert {f.relative_to(exe.parent).as_posix():sha(f) for f in exe.parent.rglob('*') if f.is_file()}==runtime
    result['status']='PASS'
except Exception as error:
    result['error']=repr(error)
    raise
finally:
    if decoder and decoder.poll() is None:decoder.terminate();decoder.wait(timeout=5)
    if app and app.poll() is None:
        command({'t':'close-app'})
        try:app.wait(timeout=10)
        except subprocess.TimeoutExpired:app.terminate();app.wait(timeout=5);result['status']='FAIL';result['cleanupError']='Owned app required termination'
    if result['status']=='PASS':
        try:
            data=(out/'app.wav').read_bytes();assert data[:4]==b'RIFF' and struct.unpack_from('<I',data,4)[0]+8==len(data)
            offset=12;chunks={}
            while offset+8<=len(data):
                tag,length=struct.unpack_from('<4sI',data,offset);chunks[tag]=data[offset+8:offset+8+length];offset+=8+length+(length&1)
            assert chunks.get(b'data')==expected*2,'Recording did not retain exact independent stereo prefix'
            result['recordingExactFrames']=2000
            result['recordingSHA256']=sha(out/'app.wav')
        except Exception as error:
            result['status']='FAIL';result['recordingError']=repr(error)
    result['nativeExitCode']=app.returncode if app else None
    if result['nativeExitCode']!=0:result['status']='FAIL'
    (out/'result.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')
if result['status']!='PASS':raise SystemExit('Programme output acceptance failed')
