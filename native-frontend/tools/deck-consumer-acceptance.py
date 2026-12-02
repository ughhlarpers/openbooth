"""Classic steady/bend/direct transitions against the actual finite routine."""
import argparse,hashlib,json,pathlib,subprocess,sys
import numpy as np
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--engine',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path)
a=p.parse_args();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False)
result=dict(status='FAIL',scope='Finite unified per-deck consumer; actual native routine with scheduled raw state mutations, not application IPC, studio backend, audio devices, private CUE or live synchronization.',rows=[])
try:
    cases=[dict(rate=rate,loop=loop,scratch=scratch,hand=hand,short=False)
           for rate in [.8,1.2] for loop in [False,True] for scratch,hand in [(False,1),(True,0)]]
    cases.extend([dict(rate=1.2,loop=loop,scratch=False,hand=1,short=True)for loop in[False,True]])
    cases.extend([dict(rate=1.2,loop=loop,scratch=scratch,hand=hand,short=False,decay=True)
                  for loop in [False,True] for scratch,hand in [(False,1),(True,-.5)]])
    for index,case in enumerate(cases):
        folder=out/str(index);folder.mkdir();track=24000;output=48000;t=np.arange(track*6)/track
        source=folder/'source.f32';source.write_bytes(np.stack([(.4*np.sin(2*np.pi*223*t)+.2*np.sin(2*np.pi*449*t))*np.exp(-9*(t%.37)),(.4*np.sin(2*np.pi*337*t)+.2*np.sin(2*np.pi*773*t))*np.exp(-11*((t+.04)%.41))],axis=1).astype('<f4').tobytes())
        jog=24576;release=jog+128 if case['short'] else 49152;start,end=(1,1.233)if case['loop']else(0,0)
        command=[sys.executable,str(pathlib.Path(__file__).with_name('native-deck-render-probe.py')),'--engine',str(a.engine.resolve()),'--source',str(source),'--out',str(folder/'native'),
                 '--steady','--rate',str(case['rate']),'--jog-frame',str(jog),'--release-frame',str(release),'--hand',str(case['hand']),'--loop-start',str(start),'--loop-end',str(end)]
        if case['scratch']:command.append('--scratch')
        if case.get('decay'):command.append('--decay-hand')
        if case['short']:command.append('--dead-stop')
        native=subprocess.run(command,capture_output=True,text=True,timeout=30);(folder/'native.log').write_text(native.stdout+native.stderr);assert native.returncode==0,native.stderr
        cpp=subprocess.run([str(a.exe.resolve()),'--decay-consumer' if case.get('decay') else '--consumer',str(folder/'cpp'),str(source),str(track),str(output),str(case['hand']),str(int(case['scratch'])),str(start),str(end),str(release),str(case['rate']),str(jog),str(int(case['short']))],capture_output=True,text=True,timeout=30)
        (folder/'cpp.log').write_text(cpp.stdout+cpp.stderr);assert cpp.returncode==0,cpp.stderr
        actual=np.fromfile(folder/'native/native.f32',dtype='<f4').reshape(-1,2);reference=np.fromfile(folder/'cpp/nudge-left.f32',dtype='<f4').reshape(-1,2);candidate=np.fromfile(folder/'cpp/nudge-stereo.f32',dtype='<f4').reshape(-1,2)
        assert actual.shape==reference.shape==candidate.shape==(144000,2) and all(np.isfinite(x).all()for x in[actual,reference,candidate])
        error=float(np.max(np.abs(actual.astype(float)-reference.astype(float))));report=json.loads((folder/'native/result.json').read_text())
        row=dict(**case,maximumReferenceSampleError=error,bitExact=actual.tobytes()==reference.tobytes(),frames=len(actual),nativeSha256=hashlib.sha256(actual.tobytes()).hexdigest(),referenceSha256=hashlib.sha256(reference.tobytes()).hexdigest())
        result['rows'].append(row);assert error<=1e-6,(case,error)
        expected=np.array([[r['frame'],r['position'],r['omega'],r['bend']]for r in report['positions']])
        expectedAnchors=np.array([[r['frame'],r['position'],r['time']]for r in report['anchors']]);assert len(expectedAnchors)==1
        for mode in ['left','stereo']:
            observed=np.loadtxt(folder/f'cpp/nudge-{mode}-motion.csv',delimiter=',');assert np.array_equal(expected,observed),('Motion differs',case)
            anchors=np.loadtxt(folder/f'cpp/nudge-{mode}-anchors.csv',delimiter=',',ndmin=2);assert np.array_equal(anchors,expectedAnchors),('Anchor differs',case)
        row.update(anchor=report['anchors'][0],paths=sorted({r['path']for r in report['positions']}),motionBitExact=True,candidateTailBitExact=np.array_equal(actual[-24000:],candidate[-24000:]))
        assert row['paths']==([1,3]if case['scratch']else[1,2]),('Path transition not exercised',row['paths'])
        assert row['candidateTailBitExact'],'Correction did not return to identical steady playback'
        print('PASS',case,'error',error,flush=True)
    assert len(result['rows'])==14
    result.update(status='PASS',cases=14,comparisonTolerance=1e-6,executableSha256=hashlib.sha256(a.exe.read_bytes()).hexdigest())
except Exception as error:result['error']=str(error);raise
finally:(out/'result.json').write_text(json.dumps(result,indent=2))
