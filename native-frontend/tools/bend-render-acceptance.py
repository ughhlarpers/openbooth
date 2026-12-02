"""Compare editable per-deck bend rendering with the actual pinned routine."""
import argparse
import hashlib
import json
import pathlib
import subprocess
import sys
import numpy as np

p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path)
p.add_argument('--engine',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path)
a=p.parse_args();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False)
result=dict(status='FAIL',scope='Actual isolated native routine versus editable finite per-deck renderer. No live engine integration, output device, studio stretch, mixer/private CUE, networking or listening claim.',rows=[])
def peaks(samples,rate):
    values=[]
    for channel in range(2):
        x=samples[rate:,channel].astype(np.float64)
        spectrum=np.abs(np.fft.rfft((x-x.mean())*np.hanning(len(x)),1<<20))
        frequencies=np.fft.rfftfreq(1<<20,1/rate);band=(frequencies>350)&(frequencies<800)
        values.append(float(frequencies[band][np.argmax(spectrum[band])]))
    return values
try:
    cases=[dict(kind='tone',trackRate=track,outputRate=output,hand=hand)
           for track,output in [(24000,48000),(44100,48000),(48000,44100)] for hand in [-1,1]]
    cases.extend([dict(kind='noise',trackRate=24000,outputRate=48000,hand=1),
                  dict(kind='transients',trackRate=24000,outputRate=48000,hand=-1)])
    cases.extend([dict(kind='tone',trackRate=24000,outputRate=48000,hand=0,scratch=True),
                  dict(kind='tone',trackRate=44100,outputRate=48000,hand=0,scratch=True),
                  dict(kind='tone',trackRate=24000,outputRate=48000,hand=-.5,scratch=True)])
    for number,case in enumerate(cases):
        folder=out/str(number);folder.mkdir();track=case['trackRate'];rate=case['outputRate'];hand=case['hand']
        t=np.arange(track*6)/track
        if case['kind']=='tone':source=np.stack([np.sin(2*np.pi*440*t),np.sin(2*np.pi*660*t)],axis=1)
        elif case['kind']=='noise':source=np.random.default_rng(21405).uniform(-.5,.5,(track*6,2))
        else:
            source=np.stack([(.4*np.sin(2*np.pi*220*t)+.2*np.sin(2*np.pi*440*t))*np.exp(-20*(t%.5)),
                             (.4*np.sin(2*np.pi*330*t)+.2*np.sin(2*np.pi*770*t))*np.exp(-20*((t+.07)%.5))],axis=1)
        path=folder/'source.f32';path.write_bytes(source.astype('<f4').tobytes())
        native=subprocess.run([sys.executable,str(pathlib.Path(__file__).with_name('native-deck-render-probe.py')),
                               '--engine',str(a.engine.resolve()),'--source',str(path),'--out',str(folder/'native'),
                               '--track-rate',str(track),'--output-rate',str(rate),'--hand',str(hand)]+(['--scratch'] if case.get('scratch') else []),capture_output=True,text=True,timeout=30)
        (folder/'native.stdout.txt').write_text(native.stdout);(folder/'native.stderr.txt').write_text(native.stderr)
        assert native.returncode==0,native.stderr
        cpp=subprocess.run([str(a.exe.resolve()),'--scratch' if case.get('scratch') else '--nudge',str(folder/'candidate'),str(hand),str(track),str(rate),str(path)],capture_output=True,text=True,timeout=30)
        (folder/'candidate.stdout.txt').write_text(cpp.stdout);(folder/'candidate.stderr.txt').write_text(cpp.stderr)
        assert cpp.returncode==0,cpp.stderr
        actual=np.fromfile(folder/'native/native.f32',dtype='<f4').reshape(-1,2)
        old=np.fromfile(folder/'candidate/nudge-left.f32',dtype='<f4').reshape(-1,2)
        candidate=np.fromfile(folder/'candidate/nudge-stereo.f32',dtype='<f4').reshape(-1,2)
        assert actual.shape==old.shape==candidate.shape==(rate*3,2)
        assert all(np.isfinite(x).all() for x in [actual,old,candidate])
        difference=float(np.max(np.abs(actual.astype(np.float64)-old.astype(np.float64))))
        assert difference<=1e-6,(case,difference)
        report=json.loads((folder/'native/result.json').read_text())
        expected=np.array([[row['frame'],row['position'],row['omega'],row['bend']] for row in report['positions']])
        motion=[np.loadtxt(folder/('candidate/nudge-'+mode+'-motion.csv'),delimiter=',') for mode in ['left','stereo']]
        assert all(np.array_equal(row,expected) for row in motion),'Renderer changed the motion trajectory'
        assert report['guardsIntact'] and report['inputSamplesUnchanged']
        row=dict(**case,frames=len(actual),nativeReconstructionMaximumSampleError=difference,
                 nativeReconstructionBitExact=actual.tobytes()==old.tobytes(),motionBitExact=True,
                 nativeSha256=hashlib.sha256(actual.tobytes()).hexdigest(),
                 reconstructedSha256=hashlib.sha256(old.tobytes()).hexdigest(),
                 candidateSha256=hashlib.sha256(candidate.tobytes()).hexdigest())
        if case.get('scratch'):
            if hand==0:
                row.update(nativeHeldDc=actual[rate:].mean(axis=0).tolist(),candidateHeldRms=np.sqrt(np.mean(candidate[rate:].astype(float)**2,axis=0)).tolist())
                assert max(row['candidateHeldRms'])==0 and max(abs(x) for x in row['nativeHeldDc'])>.01
                row['maximumAdjacentSampleStep']=float(np.max(np.abs(np.diff(candidate.astype(float),axis=0))))
                assert row['maximumAdjacentSampleStep']<.1
            else:
                # A moving reverse scratch must remain entirely unchanged.
                assert np.array_equal(actual,candidate)
        elif case['kind']=='tone':
            row.update(nativePeaksHz=peaks(actual,rate),candidatePeaksHz=peaks(candidate,rate))
            assert all(abs(value-target)<4 for value,target in zip(row['candidatePeaksHz'],[440,660]))
        result['rows'].append(row);print('PASS',case,'sample error',difference,flush=True)
    assert len(result['rows'])==11
    result.update(status='PASS',cases=11,comparisonTolerance=1e-6,pitchToleranceHz=4,
                  executableSha256=hashlib.sha256(a.exe.read_bytes()).hexdigest())
except Exception as error:result['error']=str(error);raise
finally:(out/'result.json').write_text(json.dumps(result,indent=2))
