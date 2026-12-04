"""Build the standalone Syzygy desktop."""
import argparse, hashlib, json, pathlib, shutil, subprocess, sys
from network_runtime import prepare_macos_rtc, stage_network
from windows_runtime import required_windows_crt

NATIVE=pathlib.Path(__file__).resolve().parents[1]

def clean_source_commit():
 root=NATIVE.parent
 git=['git','-C',str(root)]
 try:
  checkout,commit=subprocess.check_output([*git,'rev-parse','--show-toplevel','HEAD'],
                                          text=True,stderr=subprocess.DEVNULL).splitlines()
  if pathlib.Path(checkout).resolve()!=root:
   return None
  if subprocess.check_output([*git,'status','--porcelain','--untracked-files=all','--',NATIVE.name]):
   return None
 except (OSError,subprocess.CalledProcessError,ValueError):
  return None
 return commit

p=argparse.ArgumentParser()
p.add_argument('--juce',required=True,type=pathlib.Path)
p.add_argument('--cmake',default='cmake')
runtime=p.add_mutually_exclusive_group()
runtime.add_argument('--engine',type=pathlib.Path,help='Build the Windows compatibility app with the pinned engine executable')
runtime.add_argument('--source-only',action='store_true',help='Build with the source audio engine (the default)')
p.add_argument('--node',required=True,type=pathlib.Path)
p.add_argument('--juce-license',type=pathlib.Path,help='JUCE license file to place in the macOS app bundle')
p.add_argument('--node-license',type=pathlib.Path,help='LICENSE from the bundled Node.js distribution')
p.add_argument('--redist',type=pathlib.Path,help='Optional Microsoft VC143 x64 CRT directory for app-local runtime DLLs')
p.add_argument('--build',required=True,type=pathlib.Path)
p.add_argument('--policy-tests',action='store_true',help='Also build the separate non-shipping policy test executable')
p.add_argument('--source-policy',type=pathlib.Path,help='Identity policy for release archives and legacy-engine builds. Used by default when available.')
a=p.parse_args(); build=a.build.resolve()
source_only=a.engine is None
mac=sys.platform=='darwin'
if not mac and sys.platform!='win32':
 raise SystemExit('The native desktop builder supports Windows and macOS')
if mac and (not source_only or a.redist):
 p.error('macOS supports the source audio engine and does not accept --engine or --redist')
if mac and (not a.juce_license or not a.node_license):
 p.error('macOS requires --juce-license and --node-license')
crt_files=required_windows_crt(a.redist.resolve()) if a.redist else ()
node_source=a.node.resolve()
if mac:
 node_license=a.node_license.resolve()
 allowed={node_source.parent/'LICENSE',node_source.parent.parent/'LICENSE'}
 if node_license not in allowed:
  p.error('--node-license must be LICENSE from the same Node distribution as --node')
 mac_licenses={'JUCE-LICENSE.md':a.juce_license,'NODE-LICENSE.txt':node_license}
 for license_file in mac_licenses.values():
  if not license_file.is_file() or not license_file.stat().st_size:
   p.error(f'Required license is missing or empty: {license_file}')
try:
 node_version=subprocess.check_output([str(node_source),'--input-type=module','-e',
  "import {DatabaseSync} from 'node:sqlite'; new DatabaseSync(':memory:').close(); console.log(process.versions.node);"],
  text=True,timeout=10).strip()
except (OSError,subprocess.SubprocessError):
 p.error('--node must point to a runnable Node 24 executable with SQLite support')
if node_version.split('.')[0]!='24':
 p.error(f'--node must use Node 24, found {node_version}')
product_dir=build/'SyzygyNative_artefacts'/'Release'
package=product_dir/'Syzygy Native Preview.app' if mac else product_dir
runtime_dir=package/'Contents'/'MacOS' if mac else package
output=package/'Contents'/'Resources' if mac else package
if not mac and source_only and (output/'syzygy-engine-x64.exe').exists():
 raise SystemExit('Choose a clean build path without a legacy engine for a source build')

default_policy=NATIVE.parent/'provenance/product-identity-policy.json'
policy=a.source_policy
if policy is None and (default_policy.exists() or a.engine):
 policy=default_policy
if policy is not None and not policy.is_file():
 p.error('The source identity policy is missing. Supply a valid --source-policy path.')

def source_files():
 return {f.relative_to(NATIVE).as_posix():hashlib.sha256(f.read_bytes()).hexdigest() for f in NATIVE.rglob('*') if f.is_file() and '__pycache__' not in f.parts}
source_commit=clean_source_commit() if mac else None
sources=source_files()
identity_report=build/'source-identity.json'
if policy is not None:
 subprocess.run([sys.executable,str(NATIVE/'tools/check-source-identity.py'),
  '--root',str(NATIVE),'--policy',str(policy),'--out',str(identity_report)],check=True)
 source_identity=json.loads(identity_report.read_text(encoding='utf-8'))
else:
 source_identity={'status':'NOT_RUN','reason':'No source identity policy supplied for this development build'}
 identity_report.parent.mkdir(parents=True,exist_ok=True)
 identity_report.write_text(json.dumps(source_identity,indent=2),encoding='utf-8')

subprocess.run([sys.executable,str(NATIVE/'tools/check-rtc-dependency.py')],check=True)
rtc_vendor=NATIVE/'Network/vendor'
rtc_source=rtc_vendor/'rtc'
if mac:
 def architectures(path):
  return set(subprocess.check_output(['/usr/bin/lipo','-archs',str(path)],text=True).split())
 node_architectures=architectures(a.node)
 rtc_source=prepare_macos_rtc(rtc_vendor,build/'rtc-downloads',node_architectures)
engine_hash=hashlib.sha256(a.engine.read_bytes()).hexdigest() if a.engine else None
if a.engine and engine_hash!='b51973375012e3370bdcbfa638c4898dae86e36ec43b34300fbaad1d1e2f368f':
 raise SystemExit('Refusing to bundle a changed native engine')
generator=['-G','Xcode','-DCMAKE_XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED=NO'] if mac else ['-G','Visual Studio 17 2022','-A','x64']
subprocess.run([a.cmake,'-S',str(NATIVE),'-B',str(build),
 *generator,f'-DJUCE_SOURCE_DIR={a.juce.resolve()}',f'-DSYZYGY_SOURCE_ONLY={"ON" if source_only else "OFF"}'],check=True)
subprocess.run([a.cmake,'--build',str(build),'--config','Release','--parallel','4','--target','SyzygyNative',*(['SyzygyPolicyTests'] if a.policy_tests else [])],check=True)
if mac:
 executable=runtime_dir/'Syzygy Native Preview'
 if not architectures(executable)<=node_architectures:
  raise SystemExit('Use a Node runtime that matches the app architecture')
 output.mkdir(exist_ok=True)
if a.engine:
 shutil.copy2(a.engine,output/'syzygy-engine-x64.exe')
node=runtime_dir/('node' if mac else 'node.exe')
shutil.copy2(node_source,node)
for file in crt_files:
 shutil.copy2(file,output/file.name)
shutil.copy2(NATIVE/'Resources/Fonts/ChakraPetch-OFL.txt',output/'CHAKRA-PETCH-LICENSE.txt')
shutil.copy2(NATIVE/'Resources/Fonts/MaterialSymbolsRounded-LICENSE.txt',output/'MATERIAL-SYMBOLS-LICENSE.txt')
shutil.copy2(NATIVE/'tools/analyze.cjs',output/'analyze.cjs')
shutil.copy2(NATIVE/'tools/usb-library.mjs',output/'usb-library.mjs')
shutil.copy2(NATIVE/'tools/collection-library.mjs',output/'collection-library.mjs')
shutil.copy2(NATIVE/'tools/live-stub.cjs',output/'live-stub.cjs')
for name in ('analysis-worker.cjs','rekordbox-pdb.mjs','rekordbox-analysis.mjs','collection-reader.mjs','collection-db.mjs','collection-sqlite.mjs','collection-cipher.mjs','collection-colors.mjs','onelibrary.mjs'):
 shutil.copy2(NATIVE/'Library'/name,output/name)
stage_network(NATIVE/'Network',output/'Network',native_peer=rtc_source)
if mac:
 for name,source in mac_licenses.items():
  shutil.copy2(source,output/name)
if source_files()!=sources:raise SystemExit('Native source changed during the build; rebuild before packaging')
if source_commit is not None and clean_source_commit()!=source_commit:
 raise SystemExit('Native checkout changed during the build; rebuild before packaging')
if policy is not None and hashlib.sha256(policy.read_bytes()).hexdigest()!=source_identity['policySHA256']:raise SystemExit('Source identity policy changed during the build; rebuild before packaging')
worker=(NATIVE/'Library/analysis-worker.cjs').read_text(encoding='utf-8')
(output/'build-evidence.json').write_text(json.dumps({'nativeJUCE':True,'chromium':False,
 **({'sourceCommit':source_commit} if source_commit is not None else {}),
 'nodeVersion':node_version,
 'juceCommit':subprocess.check_output(['git','-C',str(a.juce),'rev-parse','HEAD'],text=True).strip(),
 'engineMode':'source-only' if source_only else 'pinned-live','engineSHA256':engine_hash,'analysisWorkerSHA256':hashlib.sha256(worker.encode()).hexdigest(),
 'sourceFiles':sources,'sourceIdentity':source_identity,
 'stage':'native desktop with the source-built audio engine and JUCE device output; physical audio acceptance pending' if source_only else 'native audio diagnostics checkpoint 0.10.1: fixed-size engine starvation/lost-time/stretch counters and explicit stereo quality evidence; native syncui-18/service 21, runtime DSP/clock/servo unchanged. Known held-scratch DC and stereo nudge quality remain open',
 'files':{f.relative_to(package).as_posix():hashlib.sha256(f.read_bytes()).hexdigest() for f in package.rglob('*') if f.is_file() and f.name!='build-evidence.json'}},indent=2),encoding='utf-8')
print(package)
