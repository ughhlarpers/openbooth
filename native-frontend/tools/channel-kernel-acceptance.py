"""Finite channel kernel vs hash-pinned native file renderer, never a device mode."""
import argparse, array, hashlib, json, math, pathlib, subprocess

p=argparse.ArgumentParser()
p.add_argument('--exe',type=pathlib.Path,required=True)
p.add_argument('--engine',type=pathlib.Path,required=True)
p.add_argument('--out',type=pathlib.Path,required=True)
a=p.parse_args()
exe=a.exe.resolve(strict=True); engine=a.engine.resolve(strict=True)
sha=lambda path:hashlib.sha256(path.read_bytes()).hexdigest()
if sha(engine)!='b51973375012e3370bdcbfa638c4898dae86e36ec43b34300fbaad1d1e2f368f':
    raise SystemExit('Wrong reference engine')
root=a.out.resolve();root.mkdir(parents=True,exist_ok=False)
records=[]
def run(label,command):
    r=subprocess.run(list(map(str,command)),capture_output=True,text=True,timeout=30)
    (root/(label+'.log')).write_text(r.stdout+'\n'+r.stderr,encoding='utf-8')
    if r.returncode:raise RuntimeError(f'{label} exit {r.returncode}: {r.stderr[:500]}')

cases=[('unity',[.5,.5,.5,.5,1,0]),('closed',[.5,.5,.5,.5,0,0]),
       ('trim-cut',[.2,.5,.5,.5,1,0]),('trim-boost',[1,.5,.5,.5,1,0]),
       ('eq-cut',[.5,.1,.25,.05,1,0]),('eq-boost',[.5,.9,.8,1,1,0]),
       ('fader-half',[.5,.5,.5,.5,.5,0]),('curve',[.5,.5,.5,.5,.5,1]),
       ('dynamic',[.5,.5,.5,.5,.8,0])]
# The native finite processor has a fixed observed 128-frame quantum: its
# JSON "block" field does not change output. Use matching quanta for parity.
for rate,block in [(44100,128),(48000,128),(96000,128)]:
    frames=block*64
    left=[.31*math.sin(i*2*math.pi*81/rate)+.19*math.sin(i*2*math.pi*1200/rate)+.11*math.sin(i*2*math.pi*7200/rate) for i in range(frames)]
    right=[.17*math.cos(i*2*math.pi*135/rate)-.29*math.sin(i*2*math.pi*2300/rate)+.09*math.sin(i*2*math.pi*5900/rate) for i in range(frames)]
    pcm=root/f'input-{rate}.f32';pcm.write_bytes(array.array('f',left+right).tobytes())
    for name,initial in cases:
        label=f'{name}-{rate}-{block}'
        events=[(0,initial)]
        if name=='dynamic':events += [(block*8,[.8,.05,.9,.2,.1,.7]),(block*24,[.1,.9,.2,.8,1,0]),(block*40,[.5,.5,.5,.5,0,1])]
        controls=root/(label+'.txt');controls.write_text('\n'.join(' '.join(map(str,[f,*v])) for f,v in events)+'\n')
        spec={'rate':rate,'channels':2,'frames':frames,'block':block,'processor':'channel-strip','input':str(pcm),
              'events':[{'frame':f,'params':dict(zip(['trim','eqLo','eqMidHi','eqHi','fader','fCurve'],v),model=2,colorOn=0,eqIso=0,comp=0,filterMode=0)} for f,v in events]}
        specpath=root/(label+'.json');specpath.write_text(json.dumps(spec))
        native=root/(label+'-native.f32');main=root/(label+'-editable.f32');cue=root/(label+'-cue.f32')
        run(label+'-native',[engine,'--processor',specpath,native])
        run(label+'-editable',[exe,pcm,main,cue,rate,frames,block,controls])
        for bus,ref,actual in [('programme',native,main),('preFader',pathlib.Path(str(native)+'.pre.f32'),cue)]:
            x=array.array('f');x.frombytes(ref.read_bytes());y=array.array('f');y.frombytes(actual.read_bytes())
            if len(x)!=frames*2 or len(y)!=len(x):raise RuntimeError('Wrong frame count')
            finite=all(math.isfinite(v) for v in x) and all(math.isfinite(v) for v in y)
            error=max(abs(l-r) for l,r in zip(x,y))
            row={'case':label,'bus':bus,'frames':frames,'maxAbsoluteError':error,'bitExact':x.tobytes()==y.tobytes(),'finite':finite,
                 'rms':math.sqrt(sum(v*v for v in y)/len(y)),'status':'PASS' if finite and error<=1e-6 else 'FAIL'}
            records.append(row)
closed=[r for r in records if r['case'].startswith('closed')]
cue_separate=all(r['rms']==0 if r['bus']=='programme' else r['rms']>.01 for r in closed)
result={'status':'PASS' if all(r['status']=='PASS' for r in records) and cue_separate else 'FAIL',
        'scope':'Finite current model-2 trim/three-band EQ/fader only; FX disabled; no hardware or live integration',
        'engineSha256':sha(engine),'executableSha256':sha(exe),'closedFaderProgrammeSilentCueContainsAudio':cue_separate,'comparisons':records}
(root/'result.json').write_text(json.dumps(result,indent=2)+'\n')
print(result['status'],len(records),'comparisons','max_error',max(r['maxAbsoluteError'] for r in records),'closed_cue',cue_separate)
for r in records:
    if r['status']!='PASS':print(r)
raise SystemExit(0 if result['status']=='PASS' else 1)
