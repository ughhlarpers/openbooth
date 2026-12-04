"""Create an immutable portable archive after source/runtime identity checks."""
import argparse,hashlib,json,pathlib,subprocess,zipfile,sys,tempfile
from windows_runtime import required_windows_crt
native=pathlib.Path(__file__).resolve().parents[1]
root=native.parent
p=argparse.ArgumentParser()
p.add_argument('--app',required=True,type=pathlib.Path)
p.add_argument('--output',required=True,type=pathlib.Path)
p.add_argument('--report',required=True,type=pathlib.Path)
p.add_argument('--juce-license',required=True,type=pathlib.Path)
p.add_argument('--node-license',required=True,type=pathlib.Path,help='LICENSE from the bundled Node.js distribution')
p.add_argument('--source-policy',type=pathlib.Path,default=root/'provenance/product-identity-policy.json')
a=p.parse_args()
app=a.app.resolve()
dest=a.output.resolve()
if (app/'Syzygy Native Preview.exe').is_file():required_windows_crt(app)
digest=lambda f:hashlib.sha256(f.read_bytes()).hexdigest()
if subprocess.check_output(['git','status','--porcelain','--untracked-files=all','--','native-frontend'],cwd=root,text=True).strip():raise SystemExit('Commit native sources before packaging')
manifest=app/'build-evidence.json';data=json.loads(manifest.read_text(encoding='utf-8'))
with tempfile.TemporaryDirectory(prefix='SyzygyIdentity-') as scratch:
 report=pathlib.Path(scratch)/'identity.json'
 subprocess.run([sys.executable,str(native/'tools/check-source-identity.py'),'--root',str(native),'--policy',str(a.source_policy.resolve()),'--out',str(report)],check=True)
 if data.get('sourceIdentity')!=json.loads(report.read_text(encoding='utf-8')):raise SystemExit('Source identity policy/evidence differs; rebuild first')
sources={f.relative_to(native).as_posix():digest(f) for f in native.rglob('*') if f.is_file() and '__pycache__' not in f.parts}
if data.get('sourceFiles')!=sources:raise SystemExit('Source differs from build evidence; rebuild first')
files={f.relative_to(app).as_posix():digest(f) for f in app.rglob('*') if f.is_file() and f!=manifest}
if data['files']!=files:raise SystemExit('Runtime differs from build evidence; rebuild first')
engine=app/'syzygy-engine-x64.exe'
mode=data.get('engineMode')
if mode=='source-only':
 if 'engineSHA256' not in data or data['engineSHA256'] is not None or engine.exists():
  raise SystemExit('Source build must contain only the compiled-in engine')
elif mode=='pinned-live':
 pinned='b51973375012e3370bdcbfa638c4898dae86e36ec43b34300fbaad1d1e2f368f'
 if not engine.is_file() or data.get('engineSHA256')!=pinned or digest(engine)!=pinned:
  raise SystemExit('Native engine identity differs')
else:
 raise SystemExit('Unrecognized audio engine build mode')
if dest.exists():raise SystemExit('Refusing to replace an existing delivery')
documents=[
 ('README.md',native/'README.md'),
 ('docs/BOOTH-ACCEPTANCE.md',native/'docs/BOOTH-ACCEPTANCE.md'),
 ('docs/MIXED-OS-ROOM-ACCEPTANCE.md',native/'docs/MIXED-OS-ROOM-ACCEPTANCE.md'),
 (a.report.name,a.report.resolve()),
 ('JUCE-LICENSE.md',a.juce_license.resolve()),
 ('NODE-LICENSE.txt',a.node_license.resolve()),
]
if mode=='source-only' and (app/'Syzygy Native Preview.exe').is_file():
 documents.append(('tools/mixed-room-acceptance.py',native/'tools/mixed-room-acceptance.py'))
extras=dict(documents)
documentation_names={name.casefold() for name in extras}
runtime_names={name.casefold() for name in (*files,manifest.name)}
if len(documentation_names)!=len(documents) or documentation_names & runtime_names:
 raise SystemExit('Documentation archive names overlap one another or runtime files')
for f in extras.values():
 if not f.is_file() or not f.stat().st_size:raise SystemExit(f'Required documentation is missing or empty: {f}')
data['sourceCommit']=subprocess.check_output(['git','rev-parse','HEAD'],cwd=root,text=True).strip()
data['documentation']={name:digest(f) for name,f in extras.items()}
# Keep the build evidence intact and preserve its timestamp in repeat packages.
release_manifest=json.dumps(data,indent=2).encode('utf-8')
manifest_entry=zipfile.ZipInfo.from_file(manifest,arcname=manifest.name)
dest.parent.mkdir(parents=True,exist_ok=True)
with zipfile.ZipFile(dest,'x',compression=zipfile.ZIP_DEFLATED,compresslevel=6) as z:
 for name in files:z.write(app/name,name)
 z.writestr(manifest_entry,release_manifest,compress_type=zipfile.ZIP_DEFLATED,compresslevel=6)
 for name,f in extras.items():z.write(f,name)
with zipfile.ZipFile(dest) as z:
 assert z.testzip() is None
 for name,expected in {**files,manifest.name:hashlib.sha256(release_manifest).hexdigest(),**data['documentation']}.items():assert hashlib.sha256(z.read(name)).hexdigest()==expected,name
sha=digest(dest);dest.with_suffix(dest.suffix+'.sha256.txt').write_text(sha+'  '+dest.name+'\n',encoding='utf-8')
print(json.dumps({'zip':str(dest),'bytes':dest.stat().st_size,'sha256':sha,'sourceCommit':data['sourceCommit'],'runtimeFilesVerified':len(files),'documentationFilesVerified':len(extras)},indent=2))
