"""Device-free actual JUCE regression for interrupted programme recordings."""
import argparse, hashlib, json, os, pathlib, subprocess

p=argparse.ArgumentParser()
p.add_argument('--exe',type=pathlib.Path,required=True)
p.add_argument('--goldens',type=pathlib.Path,required=True)
p.add_argument('--out',type=pathlib.Path,required=True)
a=p.parse_args()
exe=a.exe.resolve(strict=True);goldens=a.goldens.resolve(strict=True)
reference=json.loads((goldens/'result.json').read_text(encoding='utf-8'))
if len(reference.get('rows',[]))!=14 or any(not r.get('mode') or not (goldens/(r['case']+'.json')).is_file() for r in reference['rows']):
    raise SystemExit('Supply the original 14-case golden configurations, not a previous comparison output')
root=a.out.resolve();root.mkdir(parents=True,exist_ok=False)
runtime={f.relative_to(exe.parent).as_posix():hashlib.sha256(f.read_bytes()).hexdigest()
         for f in exe.parent.rglob('*') if f.is_file()}
records=[]
tests=[('recording-stop','--recording-stop-boundary-test'),('recording-opening','--recording-opening-failure-test'),('upload-lifecycle','--upload-lifecycle-test'),('source-failure','--recording-source-failure-test'),('recorder','--recorder-tests'),
       ('boundary','--recording-boundary-test'),('lifecycle','--recording-lifecycle-test'),
       ('mixer','--mixer-controls-test'),('unsupported-cue','--unsupported-cue-test'),
       ('gesture','--gesture-tests'),('midi-router','--midi-router-test'),
       ('health','--engine-health-tests'),('waveforms','--wave-raster-tests')]
for name,mode in tests:
    folder=root/name;folder.mkdir()
    target=folder/'raster' if name=='waveforms' else folder/'result.json'
    cmd=[str(exe),mode,str(target)]
    result=subprocess.run(cmd,capture_output=True,text=True,timeout=35,
        env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(folder/'profile')},
        creationflags=getattr(subprocess,'CREATE_NO_WINDOW',0))
    (folder/'stdout.txt').write_text(result.stdout,encoding='utf-8')
    (folder/'stderr.txt').write_text(result.stderr,encoding='utf-8')
    report=target/'result.json' if name=='waveforms' else target
    data=json.loads(report.read_text(encoding='utf-8')) if report.is_file() else {}
    if result.returncode or data.get('status')!='PASS':raise RuntimeError(f'{name} failed: {data}')
    if name=='source-failure':
        for key in ['sourceFailureReported','partialStereoAudioPreserved','audioStoppedAfterFailure','retryAndIntentionalStopPass','directEngineStopPreservesRecording']:
            if data.get(key) is not True:raise RuntimeError(f'Missing {key}')
        if data.get('audioDeviceOpened') is not False or data['interrupted'].get('lossCountKnown') is not False:
            raise RuntimeError('Wrong source failure evidence')
    if name=='recording-stop':
        if any(data.get(k) is not True for k in ['exactRequestedStereoPrefix','laterProgrammeAndFailureExcluded','programmeAfterStopObserved']) or data.get('audioDeviceOpened') is not False:
            raise RuntimeError('STOP REC prefix/admission failure')
    if name=='recording-opening':
        if any(data.get(k) is not True for k in ['pendingOpenFailureRetained','intentionalPendingCancellationUnpoisoned','nextTakeHealthy']) or data.get('audioDeviceOpened') is not False:
            raise RuntimeError('Recording opening failure/cancel/retry contract')
    if name=='upload-lifecycle':
        if data.get('inactiveLoadCompleted')!=1 or data.get('cancelledCallbacks')!=[1]*4 or data.get('retryCallbacks')!=[1]*4 or data.get('ownersRetired')!=9 or data.get('unexpectedCallbacks')!=0 or data.get('staleTransportReplayed') is not False or data.get('retryTransportObserved') is not True:
            raise RuntimeError('Upload completion/ownership/epoch failure')
    if name=='recorder' and len(data['rows'])!=9:raise RuntimeError('Expected nine recorder cases')
    records.append({'case':name,'status':'PASS','report':str(report.relative_to(root))})
    print('PASS',name,flush=True)
dest=root/'goldens'
cmd=[str(exe),'--engine-goldens',str(exe.parent/'syzygy-engine-x64.exe'),str(goldens),str(dest)]
result=subprocess.run(cmd,capture_output=True,text=True,timeout=60,
    env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(root/'goldens-profile')},
    creationflags=getattr(subprocess,'CREATE_NO_WINDOW',0))
(root/'goldens.log').write_text(result.stdout+'\n'+result.stderr,encoding='utf-8')
data=json.loads((dest/'result.json').read_text(encoding='utf-8'))
if result.returncode or data.get('status')!='PASS' or len(data['rows'])!=14:raise RuntimeError('Audio golden regression')
records.append({'case':'audio-goldens','status':'PASS','comparisons':14,'report':'goldens/result.json'})
after={f.relative_to(exe.parent).as_posix():hashlib.sha256(f.read_bytes()).hexdigest()
       for f in exe.parent.rglob('*') if f.is_file()}
if runtime!=after:raise RuntimeError('Runtime changed during acceptance')
report={'status':'PASS','scope':'Actual JUCE executable with owned device-free child; finite native goldens; no output/MIDI hardware',
        'runtimeFiles':runtime,'tests':records,'experimentalDspLinked':False}
(root/'result.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
print('PASS',len(records),'groups; 14 exact audio goldens')
