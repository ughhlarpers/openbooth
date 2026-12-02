import argparse,json,math,pathlib,subprocess
p=argparse.ArgumentParser();p.add_argument('--exe',type=pathlib.Path,required=True);p.add_argument('--out',type=pathlib.Path,required=True);a=p.parse_args();exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False)
def run(mode,name):
 file=out/name;subprocess.run([str(exe),'--'+mode,str(file)],check=True,timeout=35,creationflags=subprocess.CREATE_NO_WINDOW);return json.loads(file.read_text(encoding='utf-8'))
audio=run('native-mixer-audio-test','audio.json');assert audio['status']=='CAPTURED' and audio['mainsPeak']<1e-8,audio
rows={r['case']:r for r in audio['rows']};assert len(rows)==9
for r in rows.values():assert r['frames']>12000 and all(math.isfinite(v) for v in [r['rms'],*r['tones']]),r
base=rows['unity'];assert base['rms']>1e-4
assert rows['fader-off']['rms']<base['rms']*1e-4
assert .001<rows['fader-half']['rms']/base['rms']<.9
ratios={name:[v/b for v,b in zip(r['tones'],base['tones'])] for name,r in rows.items()}
assert ratios['low-cut'][0]<.3 and ratios['low-cut'][2]>.6
assert ratios['mid-cut'][1]<.4
assert ratios['high-cut'][2]<.3 and ratios['high-cut'][0]>.6
assert ratios['filter-low'][2]<ratios['filter-low'][0]*.3
assert ratios['filter-high'][0]<ratios['filter-high'][2]*.3
assert .001<rows['trim-low']['rms']/base['rms']<.8
four=run('native-four-deck-audio-test','four-decks.json');assert four['status']=='CAPTURED' and four['mainsPeak']<1e-8
assert len(four['rows'])==5
reference=four['rows'][0]['tones'];assert all(math.isfinite(v) and v>.001 for v in reference),reference
for row in four['rows'][1:]:
 assert row['frames']>12000
 for i,(v,b) in enumerate(zip(row['tones'],reference)):
  assert math.isfinite(v) and (v/b<.1 if i==row['closedChannel'] else v/b>.7),(row,i)
controls=run('mixer-controls-test','controls.json');assert controls['status']=='PASS' and controls['simulation']
ipc=json.loads((out/'controls.ipc.json').read_text(encoding='utf-8'));messages=ipc['messages']
params={(m['node'],m['name']):m['value'] for m in messages if m['t']=='param'}
for i in range(4):
 for name,value in [('trim',.6),('eqHi',.25),('eqMidHi',.35),('eqLo',.45),('color',.7),('fader',.4)]:assert abs(params['strip'+str(i),name]-value)<1e-8,(i,name)
route=next(m for m in messages if m['t']=='route');assert route['outChannels']==4 and route['deckChannel']==[0,1,2,3]
for node,value in [('cue0',0),('cue1',1),('cue2',0),('cue3',0),('phones',.6),('phonesCueBlend',math.sqrt(.5)),('phonesMasterBlend',math.sqrt(.5)),('monitorGain',.75),('cueMonLevel',0),('mainMonGain',1),('masterCue',0)]:assert abs(params[node,'gain']-value)<1e-8,node
reject=run('unsupported-cue-test','reject.json');assert reject['status']=='PASS' and reject['unsupportedPrivateCueRejected']
result={'status':'PASS','nativeAudio':'Actual engine, shared OS endpoint; hold=0 and mainOut=0; no audible playback','audioCases':len(rows),'liveFourDeckCases':len(four['rows']),'rmsRatios':{k:r['rms']/base['rms'] for k,r in rows.items()},'toneRatios':ratios,'mainsPeak':audio['mainsPeak'],'cueCommands':'SIMULATED four-channel engine; not physical headphones validation','unsupportedPrivateCueRejected':True}
(out/'result.json').write_text(json.dumps(result,indent=2),encoding='utf-8');print(json.dumps(result,indent=2))
