"""Exercise native adapter rejection paths without opening any audio device."""
import argparse,json,pathlib,subprocess
p=argparse.ArgumentParser();p.add_argument('--exe',type=pathlib.Path,required=True);p.add_argument('--out',type=pathlib.Path,required=True);a=p.parse_args()
out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);exe=a.exe.resolve();engine=exe.parent/'syzygy-engine-x64.exe'
def check(name,mode='--offline',frames=1,override=None,existing=False):
    root=out/name;source=root/'source';dest=root/'output';source.mkdir(parents=True);dest.mkdir()
    (source/'result.json').write_text(json.dumps({'rows':[{'case':'guard','mode':mode,'sha256':'unused'}]}))
    (source/'guard.json').write_text(json.dumps({'rate':48000,'channels':2,'frames':frames}))
    sentinel=dest/'guard.f32'
    if existing:sentinel.write_bytes(b'preserve-this-output')
    r=subprocess.run([str(exe),'--engine-goldens',str(override or engine),str(source),str(dest)],timeout=10,creationflags=subprocess.CREATE_NO_WINDOW)
    assert r.returncode!=0,name
    if existing:assert sentinel.read_bytes()==b'preserve-this-output'
    else:assert not sentinel.exists()
    return {'case':name,'status':'PASS','audioDeviceOpened':False}
bad=out/'not-an-engine.exe';bad.write_bytes(b'Not an executable')
rows=[check('reject-changed-engine',override=bad),check('reject-live-mode',mode='--live'),
      check('reject-zero-frames',frames=0),check('reject-fractional-frames',frames=1.5),
      check('preserve-existing-output',existing=True)]
(out/'result.json').write_text(json.dumps({'status':'PASS','rows':rows},indent=2));print('PASS',len(rows),'native adapter guards')
