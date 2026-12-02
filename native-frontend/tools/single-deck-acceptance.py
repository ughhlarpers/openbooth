"""Real USB read-only/native GUI tests plus simulated live IPC. Never enables audio."""
import argparse,hashlib,json,math,os,pathlib,struct,subprocess
p=argparse.ArgumentParser();p.add_argument('--exe',type=pathlib.Path,required=True);p.add_argument('--usb',type=pathlib.Path,required=True)
p.add_argument('--track-id',type=int,default=1);p.add_argument('--out',type=pathlib.Path,required=True)
a=p.parse_args();exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False)
env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/'profile')};node=exe.parent/'node.exe';adapter=exe.parent/'usb-library.mjs'
def run(args):subprocess.run(list(map(str,args)),env=env,check=True,timeout=200,creationflags=subprocess.CREATE_NO_WINDOW)
def read(name):return json.loads((out/name).read_text(encoding='utf-8'))
def digest(file):return hashlib.sha256(file.read_bytes()).hexdigest()
run([node,adapter,'catalog',a.usb,out/'catalog.json']);catalog=read('catalog.json')
selected=next(t for t in catalog['tracks'] if t['id']==a.track_id)
files=[a.usb/'PIONEER/rekordbox/export.pdb']
for suffix in ['.DAT','.EXT','.2EX']:
    file=a.usb/pathlib.Path(selected['analyzePath'].lstrip('/')).with_suffix(suffix)
    if file.is_file():files.append(file)
before={str(f):{'sha256':digest(f),'modifiedNs':f.stat().st_mtime_ns} for f in files}
run([exe,'--usb-render',out/'usb.png',a.usb,a.track_id]);usb=read('usb.json')
assert usb['status']=='PASS' and usb['prepared'] and not usb['analysisWorkerInvoked'],usb
assert usb['nativeFileRender'] and usb['tracks']==len(catalog['tracks'])
assert usb['playlistOrder'] and usb['searchWorks'] and usb['gridImmediate'] and usb['gridUndo'] and usb['gridBpmLive']
assert not pathlib.Path(usb['temporaryDirectory']).exists(),'Temporary decoded PCM retained'
run([node,adapter,'track',a.usb,a.track_id,out/'prepared.json']);prepared=read('prepared.json')
run([exe,'--capture',out/'direct-file.png',prepared['audio']]);direct=read('direct-file.json')
assert direct['prepared'] and not direct['analysisWorkerInvoked'],direct
assert abs(direct['gridBpm']-usb['savedGridBpm'])<.00001,'Local grid override did not survive restart'
pcm=struct.unpack('<'+'f'*((out/'usb.f32').stat().st_size//4),(out/'usb.f32').read_bytes())
assert len(pcm)==48000*8*2 and all(math.isfinite(x) for x in pcm)
rms=math.sqrt(sum(x*x for x in pcm)/len(pcm));assert rms>1e-5
run([exe,'--native-controls-test',out/'controls']);controls=read('controls/result.json');ipc=read('controls/ipc.json')
assert controls['status']=='PASS' and controls['simulation'] and not controls['audioDeviceOpened']
opened_strips={m['node'] for m in ipc['messages'] if m['t']=='param' and m.get('name')=='fader' and abs(m.get('value',0)-.7)<1e-8}
assert opened_strips=={'strip0','strip1','strip2','strip3'},'Live strips must be initialized before playback'
assert sorted(m['id'] for m in ipc['messages'] if m['t']=='time')==list(range(1,11))
assert sum(p['frames'] for p in ipc['patches'])==controls['pcmFrames']
offset=0
for patch in ipc['patches']:
    assert patch['off']==offset and patch['channels']==2;offset+=patch['frames']
assert abs(ipc['patches'][0]['left1']-.3*math.sin(2*math.pi*440/24000))<1e-6
assert abs(ipc['patches'][0]['right1']-.3*math.sin(2*math.pi*660/24000))<1e-6
transports=[m for m in ipc['messages'] if m['t']=='transport'];assert transports and transports[0]['playing'] and not transports[-1]['playing']
assert any(abs(m['rate']-1.01)<1e-8 for m in transports)
assert any(m['t']=='mt' and not m['on'] for m in ipc['messages'])
assert any(m['t']=='param' and m.get('node')=='strip0' and m.get('name')=='fader' and abs(m['value']-.4)<1e-8 for m in ipc['messages'])
marker=next(i for i,m in enumerate(ipc['messages']) if m['t']=='param' and m.get('node')=='strip0' and m.get('name')=='fader' and abs(m['value']-.65)<1e-8)
assert controls['controlSentDuringUpload'] and marker<max(i for i,m in enumerate(ipc['messages']) if m['t']=='patch'),'PCM upload blocked interactive controls'
loops=[m for m in ipc['messages'] if m['t']=='loop'];assert loops and loops[0]['active'] and not loops[-1]['active']
times=[m['at_ns'] for m in ipc['messages'] if 'at_ns' in m];assert all(n>0 for n in times) and times==sorted(times)
after={str(f):{'sha256':digest(f),'modifiedNs':f.stat().st_mtime_ns} for f in files};assert before==after,'USB preparation changed'
result={'status':'PASS','audioDeviceOpened':False,'catalogTracks':len(catalog['tracks']),'playlistAndFolderCount':len(catalog['playlists']),
 'playlistEntries':len(catalog['entries']),'preparedUsb':usb,'directFilePreparedReuse':direct,'localGridPersistence':True,
 'nonSilentRender':{'rms':rms,'peak':max(map(abs,pcm)),'frames':len(pcm)//2},'liveControlEvidence':'SIMULATED IPC, not hardware playback',
 'controls':controls,'controlInterleavedDuringUpload':True,'usbReadOnly':before==after,'usbFiles':before}
(out/'result.json').write_text(json.dumps(result,indent=2),encoding='utf-8');print(json.dumps(result,indent=2))
