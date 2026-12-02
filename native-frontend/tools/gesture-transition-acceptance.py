"""Native finite loop/release differentials; no live engine or audio devices."""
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
result=dict(status='FAIL',scope='Isolated native numeric deck routine versus editable gesture renderer; no application IPC/event scheduler, device, private CUE, live sync or listening claim.',rows=[])
try:
    cases=[]
    for hand in [-1,1]:
        for loop in [False,True]:cases.append(dict(name=f'bend-{hand}-loop-{loop}',hand=hand,scratch=False,loop=loop,release=-1,rate=48000))
    for scratch,hand in [(False,1),(False,-1),(True,0),(True,-.5)]:
        for loop in [False,True]:cases.append(dict(name=f'release-{scratch}-{hand}-loop-{loop}',hand=hand,scratch=scratch,loop=loop,release=38400,rate=48000))
    cases.append(dict(name='odd-hop-loop-release',hand=1,scratch=False,loop=True,release=38400,rate=44100))
    for index,case in enumerate(cases):
        folder=out/str(index);folder.mkdir();rate=case['rate'];track=24000
        t=np.arange(track*6)/track
        # Asymmetric, nonperiodic transient material makes accidental wrong
        # loop epochs or lost path transitions visible in exact comparisons.
        if case['scratch'] and case['hand']==0:
            pcm=np.stack([np.sin(2*np.pi*440*t),np.sin(2*np.pi*660*t)],axis=1)
        else:
            pcm=np.stack([(.4*np.sin(2*np.pi*223*t)+.2*np.sin(2*np.pi*449*t))*np.exp(-9*(t%.37)),
                          (.4*np.sin(2*np.pi*337*t)+.2*np.sin(2*np.pi*773*t))*np.exp(-11*((t+.04)%.41))],axis=1)
        source=folder/'source.f32';source.write_bytes(pcm.astype('<f4').tobytes())
        loopStart,loopEnd=(1,1.233) if case['loop'] else (0,0)
        command=[sys.executable,str(pathlib.Path(__file__).with_name('native-deck-render-probe.py')),'--engine',str(a.engine.resolve()),'--source',str(source),
                 '--out',str(folder/'native'),'--track-rate',str(track),'--output-rate',str(rate),'--hand',str(case['hand']),
                 '--release-frame',str(case['release']),'--loop-start',str(loopStart),'--loop-end',str(loopEnd)]
        if case['scratch']:command.append('--scratch')
        native=subprocess.run(command,capture_output=True,text=True,timeout=30)
        (folder/'native.stdout.txt').write_text(native.stdout);(folder/'native.stderr.txt').write_text(native.stderr)
        assert native.returncode==0,native.stderr
        cpp=subprocess.run([str(a.exe.resolve()),'--transition',str(folder/'candidate'),str(source),str(track),str(rate),str(case['hand']),str(int(case['scratch'])),
                            str(loopStart),str(loopEnd),str(case['release'])],capture_output=True,text=True,timeout=30)
        (folder/'candidate.stdout.txt').write_text(cpp.stdout);(folder/'candidate.stderr.txt').write_text(cpp.stderr)
        assert cpp.returncode==0,cpp.stderr
        report=json.loads((folder/'native/result.json').read_text())
        actual=np.fromfile(folder/'native/native.f32',dtype='<f4').reshape(-1,2)
        reference=np.fromfile(folder/'candidate/nudge-left.f32',dtype='<f4').reshape(-1,2)
        candidate=np.fromfile(folder/'candidate/nudge-stereo.f32',dtype='<f4').reshape(-1,2)
        assert actual.shape==reference.shape==candidate.shape==(rate*3,2)
        assert all(np.isfinite(x).all() for x in [actual,reference,candidate])
        error=float(np.max(np.abs(actual.astype(float)-reference.astype(float))))
        row=dict(**case,maximumReferenceSampleError=error,bitExact=actual.tobytes()==reference.tobytes(),frames=len(actual),
                 nativeSha256=hashlib.sha256(actual.tobytes()).hexdigest(),referenceSha256=hashlib.sha256(reference.tobytes()).hexdigest())
        result['rows'].append(row)
        assert error<=1e-6,(case,error)
        expected=np.array([[r['frame'],r['position'],r['omega'],r['bend']] for r in report['positions']])
        for mode in ['left','stereo']:
            motion=np.loadtxt(folder/f'candidate/nudge-{mode}-motion.csv',delimiter=',')
            assert np.array_equal(motion,expected),('Motion changed',case)
            if case['release']>=0:
                anchors=np.loadtxt(folder/f'candidate/nudge-{mode}-anchors.csv',delimiter=',',ndmin=2)
                expectedAnchors=np.array([[r['frame'],r['position'],r['time']] for r in report['anchors']])
                assert len(expectedAnchors)==1 and np.array_equal(anchors,expectedAnchors),('Release anchor changed',case,anchors,expectedAnchors)
                row['anchor']=report['anchors'][0]
        if case['release']>=0:
            row['candidateTailBitExact']=np.array_equal(actual[-rate//2:],candidate[-rate//2:])
            assert row['candidateTailBitExact'],'Candidate failed to return to exact canonical playback'
            if case['scratch'] and case['hand']==0:
                quiet=candidate[rate//2:case['release']]
                row['heldRms']=np.sqrt(np.mean(quiet.astype(float)**2,axis=0)).tolist();assert max(row['heldRms'])==0
        row['motionBitExact']=True
        print('PASS',case['name'],'error',error,flush=True)
    assert len(result['rows'])==13
    result.update(status='PASS',cases=len(cases),executableSha256=hashlib.sha256(a.exe.read_bytes()).hexdigest(),comparisonTolerance=1e-6)
except Exception as error:result['error']=str(error);raise
finally:(out/'result.json').write_text(json.dumps(result,indent=2))
