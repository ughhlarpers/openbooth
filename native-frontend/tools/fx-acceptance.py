"""Exercise native Beat FX audio and UI routing; no audible playback or hardware input."""
import argparse,json,math,pathlib,subprocess
p=argparse.ArgumentParser();p.add_argument('--exe',type=pathlib.Path,required=True);p.add_argument('--out',type=pathlib.Path,required=True)
a=p.parse_args();exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False)
def run(mode,name):
    target=out/name
    subprocess.run([str(exe),'--'+mode,str(target)],check=True,timeout=55,creationflags=subprocess.CREATE_NO_WINDOW)
    return json.loads(target.read_text(encoding='utf-8'))
audio=run('native-fx-audio-test','audio.json')
assert audio['status']=='CAPTURED' and audio['mainsPeak']<1e-8,audio
rows=audio['rows'];assert len(rows)==20
for r in rows:
    assert r['frames']>12000 and r['finite'] and math.isfinite(r['rms']) and r['peak']<2,r
    if r['stage']!=14:assert r['rms']>1e-5,r # Vinyl brake intentionally stops the signal.
base=rows[0]['rms']
assert rows[1]['rms']>base*1.2,'Delay must affect actual programme audio'
assert rows[2]['rms']>base*1.4,'Echo must affect actual programme audio'
assert .75<rows[18]['rms']/rows[2]['rms']<1.25,'Channel assignment must feed the FX graph'
assert .8<rows[19]['rms']/base<1.2,'Switching off must recover the dry programme'
controls=run('fx-controls-test','controls.json');assert controls['status']=='PASS' and controls['simulation']
messages=json.loads((out/'controls.ipc.json').read_text(encoding='utf-8'))['messages']
params={(m['node'],m['name']):m['value'] for m in messages if m['t']=='param'}
for name,value in [('fx',16),('beats',.75),('timeMul',.6),('depth',.7),('on',1),('fHi',0),('fMid',1),('fLow',1),('desk',2)]:
    assert abs(params['fx',name]-value)<1e-8,(name,params)
assert params['masterDry','gain']==0 and params['masterFxSend','gain']==1
for i in range(4):assert params[f'dry{i}','gain']==1 and params[f'fxSend{i}','gain']==0
assert any(m.get('op')=='target' and m.get('tau')==.008 for m in messages),'Preserve assignment smoothing'
grids=[m for m in messages if m['t']=='grid']
assert abs(grids[-1]['bps']-2.25)<1e-8 and len(grids)<=6,'Knob edits must not restart the FX clock'
assert controls['automaticTempoFollowsPitch']
layout=run('mixer-layout-test','layout.json');assert layout['status']=='PASS' and len(layout['rows'])==24
result={'status':'PASS','nativeAudioCases':20,'effectsExercised':17,'layoutCases':24,'mainsPeak':audio['mainsPeak'],
        'delayRmsRatio':rows[1]['rms']/base,'echoRmsRatio':rows[2]['rms']/base,'offRmsRatio':rows[19]['rms']/base,
        'nativeAudio':'Actual Rust graph; hold=0 and mainOut=0; not a listening or latency test',
        'controls':'SIMULATED IPC receiver; no physical MIDI or headphone claim'}
(out/'result.json').write_text(json.dumps(result,indent=2),encoding='utf-8');print(json.dumps(result,indent=2))
