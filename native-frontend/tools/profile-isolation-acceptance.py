"""Verify automatic CLI profile isolation before exercising MIDI Learn."""
import argparse,hashlib,json,os,pathlib,subprocess
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);a=p.parse_args();exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False)
env=dict(os.environ);env.pop('SYZYGY_NATIVE_PREVIEW_HOME',None);default=pathlib.Path(os.environ['APPDATA'])/'SyzygyNativePreview/midi-v1.json';digest=lambda:hashlib.sha256(default.read_bytes()).hexdigest() if default.exists() else None;before=digest()
def run(args,environment):subprocess.run([str(exe),*map(str,args)],env=environment,check=True,timeout=20,creationflags=subprocess.CREATE_NO_WINDOW)
# This mode never opens a MIDI panel or persists a mapping. Require its guard
# and registry evidence before running any unconfigured persistence test.
probe=out/'probe.json';run(['--acceptance-profile-probe','--midi-picker-test',probe],env);r=json.loads(probe.read_text(encoding='utf-8'));assert r['targetIsAcceptance'] and r['automaticTestProfile'] and r['configuredProfile']==r['automaticTestProfile'];assert not pathlib.Path(r['automaticTestProfile']).exists()
auto=out/'automatic.json';run(['--midi-picker-test',auto],env);r=json.loads(auto.read_text(encoding='utf-8'));assert r['status']=='PASS' and r['soundColorPicker'] and r['automaticTestProfile'];assert not pathlib.Path(r['automaticTestProfile']).exists() and digest()==before
provided=out/'provided-profile';file=out/'provided.json';run(['--midi-picker-test',file],{**env,'SYZYGY_NATIVE_PREVIEW_HOME':str(provided)});r=json.loads(file.read_text(encoding='utf-8'));assert r['status']=='PASS' and not r['automaticTestProfile'];assert (provided/'SyzygyNativePreview/midi-v1.json').exists() and digest()==before
result={'status':'PASS','automaticProfileRemoved':True,'explicitProfileRespected':True,'defaultPreviewProfileUnchanged':True,'audioDeviceOpened':False,'physicalMIDI':False};(out/'result.json').write_text(json.dumps(result,indent=2),encoding='utf-8');print(json.dumps(result,indent=2))
