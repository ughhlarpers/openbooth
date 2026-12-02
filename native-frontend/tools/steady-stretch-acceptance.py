"""Separate classic stretch reconstruction parity from musical quality."""
import argparse,hashlib,json,pathlib,subprocess,sys
import numpy as np
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--engine',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path)
a=p.parse_args();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False)
result=dict(status='FAIL',qualityStatus='UNTESTED',scope='Finite actual native classic stretch routine; separate studio processor absent. No live engine replacement, devices, CUE, synchronization, studio parity or listening claim.',rows=[],qualityIssues=[])
try:
    cases=[dict(kind='tone',track=track,output=output,rate=rate,loop=loop)
           for track,output in [(24000,48000),(44100,48000),(48000,44100)] for rate in [.8,1.2] for loop in [False,True]]
    cases.extend([dict(kind='noise',track=24000,output=48000,rate=1.2,loop=True),dict(kind='transients',track=24000,output=48000,rate=.8,loop=False)])
    for i,case in enumerate(cases):
        folder=out/str(i);folder.mkdir();track=case['track'];rate=case['output'];t=np.arange(track*6)/track
        if case['kind']=='tone':pcm=np.stack([np.sin(2*np.pi*440*t),np.sin(2*np.pi*660*t)],axis=1)
        elif case['kind']=='noise':pcm=np.random.default_rng(21405).uniform(-.5,.5,(len(t),2))
        else:pcm=np.stack([(.4*np.sin(2*np.pi*223*t)+.2*np.sin(2*np.pi*449*t))*np.exp(-9*(t%.37)),(.4*np.sin(2*np.pi*337*t)+.2*np.sin(2*np.pi*773*t))*np.exp(-11*((t+.04)%.41))],axis=1)
        source=folder/'source.f32';source.write_bytes(pcm.astype('<f4').tobytes());start,end=(1,1.233)if case['loop']else(0,0)
        native=subprocess.run([sys.executable,str(pathlib.Path(__file__).with_name('native-deck-render-probe.py')),'--engine',str(a.engine.resolve()),'--source',str(source),'--out',str(folder/'native'),
                               '--track-rate',str(track),'--output-rate',str(rate),'--steady','--rate',str(case['rate']),'--loop-start',str(start),'--loop-end',str(end)],capture_output=True,text=True,timeout=30)
        (folder/'native.log').write_text(native.stdout+native.stderr);assert native.returncode==0,native.stderr
        cpp=subprocess.run([str(a.exe.resolve()),'--steady',str(folder/'cpp'),str(source),str(track),str(rate),str(case['rate']),str(start),str(end)],capture_output=True,text=True,timeout=30)
        (folder/'cpp.log').write_text(cpp.stdout+cpp.stderr);assert cpp.returncode==0,cpp.stderr
        actual=np.fromfile(folder/'native/native.f32',dtype='<f4').reshape(-1,2);own=np.fromfile(folder/'cpp/steady.f32',dtype='<f4').reshape(-1,2)
        assert actual.shape==own.shape==(rate*3,2) and np.isfinite(actual).all() and np.isfinite(own).all()
        error=float(np.max(np.abs(actual.astype(float)-own.astype(float))))
        row=dict(**case,frames=len(actual),maximumSampleError=error,bitExact=actual.tobytes()==own.tobytes(),nativeSha256=hashlib.sha256(actual.tobytes()).hexdigest(),reconstructionSha256=hashlib.sha256(own.tobytes()).hexdigest())
        result['rows'].append(row);assert error<=1e-6,(case,error)
        report=json.loads((folder/'native/result.json').read_text());expected=np.array([[r['frame'],r['stretchRead'],r['stretchRaw'],r['fadeRemaining']]for r in report['positions']]);observed=np.loadtxt(folder/'cpp/steady-motion.csv',delimiter=',')
        assert np.array_equal(expected,observed),('Stretch trajectory differs',case);row['motionBitExact']=True
        assert all(r['path']==1 for r in report['positions']) and report['guardsIntact'] and report['inputSamplesUnchanged']
        if case['kind']=='tone' and not case['loop']:
            peaks=[]
            for channel,target in enumerate([440,660]):
                x=own[rate:,channel].astype(float);v=np.abs(np.fft.rfft((x-x.mean())*np.hanning(len(x)),1<<20));f=np.fft.rfftfreq(1<<20,1/rate);band=(f>350)&(f<800);peak=float(f[band][np.argmax(v[band])]);peaks.append(peak)
                if abs(peak-target)>=4:result['qualityIssues'].append(dict(case=i,channel=channel,target=target,peakHz=peak))
            row['peaksHz']=peaks
        print('PASS parity',case,'error',error,flush=True)
    assert len(result['rows'])==14
    result.update(status='PASS',qualityStatus='PARTIAL'if result['qualityIssues']else'PASS_FOR_NONLOOP_TONE_FIXTURES',cases=14,comparisonTolerance=1e-6,pitchToleranceHz=4,executableSha256=hashlib.sha256(a.exe.read_bytes()).hexdigest())
except Exception as error:result['error']=str(error);raise
finally:(out/'result.json').write_text(json.dumps(result,indent=2))
