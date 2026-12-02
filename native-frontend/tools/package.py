"""Create an immutable portable archive after source/runtime identity checks."""
import argparse,hashlib,json,pathlib,subprocess,zipfile,sys,tempfile
p=argparse.ArgumentParser();p.add_argument('--app',required=True,type=pathlib.Path);p.add_argument('--output',required=True,type=pathlib.Path);p.add_argument('--report',required=True,type=pathlib.Path);p.add_argument('--juce-license',required=True,type=pathlib.Path);a=p.parse_args()
native=pathlib.Path(__file__).resolve().parents[1];root=native.parent;app=a.app.resolve();dest=a.output.resolve()
digest=lambda f:hashlib.sha256(f.read_bytes()).hexdigest()
if subprocess.check_output(['git','status','--porcelain','--untracked-files=all','--','native-frontend'],cwd=root,text=True).strip():raise SystemExit('Commit native sources before packaging')
manifest=app/'build-evidence.json';data=json.loads(manifest.read_text(encoding='utf-8'))
with tempfile.TemporaryDirectory(prefix='SyzygyIdentity-') as scratch:
 report=pathlib.Path(scratch)/'identity.json'
 subprocess.run([sys.executable,str(native/'tools/check-source-identity.py'),'--root',str(native),'--policy',str(root/'provenance/product-identity-policy.json'),'--out',str(report)],check=True)
 if data.get('sourceIdentity')!=json.loads(report.read_text(encoding='utf-8')):raise SystemExit('Source identity policy/evidence differs; rebuild first')
sources={f.relative_to(native).as_posix():digest(f) for f in native.rglob('*') if f.is_file() and '__pycache__' not in f.parts}
if data.get('sourceFiles')!=sources:raise SystemExit('Source differs from build evidence; rebuild first')
files={f.relative_to(app).as_posix():digest(f) for f in app.rglob('*') if f.is_file() and f!=manifest}
if data['files']!=files:raise SystemExit('Runtime differs from build evidence; rebuild first')
if digest(app/'syzygy-engine-x64.exe')!=data['engineSHA256'] or data['engineSHA256']!='b51973375012e3370bdcbfa638c4898dae86e36ec43b34300fbaad1d1e2f368f':raise SystemExit('Native engine identity differs')
if dest.exists():raise SystemExit('Refusing to replace an existing delivery')
extras={'README.md':native/'README.md',a.report.name:a.report.resolve(),'JUCE-LICENSE.md':a.juce_license.resolve()}
if len(extras)!=3 or any(name in files or name==manifest.name for name in extras):raise SystemExit('Documentation archive names overlap runtime files')
for f in extras.values():
 if not f.is_file():raise SystemExit('Required documentation is missing')
data['sourceCommit']=subprocess.check_output(['git','rev-parse','HEAD'],cwd=root,text=True).strip();data['documentation']={name:digest(f) for name,f in extras.items()}
manifest.write_text(json.dumps(data,indent=2),encoding='utf-8');dest.parent.mkdir(parents=True,exist_ok=True)
with zipfile.ZipFile(dest,'x',compression=zipfile.ZIP_DEFLATED,compresslevel=6) as z:
 for name in [*files,manifest.name]:z.write(app/name,name)
 for name,f in extras.items():z.write(f,name)
with zipfile.ZipFile(dest) as z:
 assert z.testzip() is None
 for name,expected in {**files,manifest.name:digest(manifest),**data['documentation']}.items():assert hashlib.sha256(z.read(name)).hexdigest()==expected,name
sha=digest(dest);dest.with_suffix(dest.suffix+'.sha256.txt').write_text(sha+'  '+dest.name+'\n',encoding='utf-8')
print(json.dumps({'zip':str(dest),'bytes':dest.stat().st_size,'sha256':sha,'sourceCommit':data['sourceCommit'],'runtimeFilesVerified':len(files),'documentationFilesVerified':len(extras)},indent=2))
