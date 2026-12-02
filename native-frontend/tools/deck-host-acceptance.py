"""Run finite ownership tests in Release/ASan and retain exact reuse evidence."""
import argparse,hashlib,json,os,pathlib,subprocess
p=argparse.ArgumentParser()
for flag in ['exe','asan-exe','asan-runtime-directory','dumpbin','dsp-exe','out']:p.add_argument('--'+flag,required=True,type=pathlib.Path)
p.add_argument('--dsp-evidence',action='append',required=True,type=pathlib.Path)
a=p.parse_args();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False)
result=dict(status='FAIL',scope='Finite ownership, bounded asset handoff and delegated DSP; no device callback deadline, mixer, CUE, event scheduler, application, WAN or macOS acceptance.',runs=[])
def sha(path):return hashlib.sha256(path.read_bytes()).hexdigest()
try:
    for name,exe in [('release',a.exe),('asan',a.asan_exe)]:
        folder=out/name;folder.mkdir()
        env={**os.environ,'PATH':str(a.asan_runtime_directory.resolve())+os.pathsep+os.environ['PATH'],'ASAN_OPTIONS':'halt_on_error=1'}
        run=subprocess.run([str(exe.resolve()),str(folder/'result.json')],capture_output=True,text=True,timeout=45,env=env,creationflags=subprocess.CREATE_NO_WINDOW)
        (folder/'stdout.txt').write_text(run.stdout);(folder/'stderr.txt').write_text(run.stderr)
        assert run.returncode==0,(name,run.returncode,run.stderr)
        data=json.loads((folder/'result.json').read_text())
        assert data['status']=='PASS' and data['concurrentLoadIntents']==500 and data['appliedLoadIntents']+data['retiredStaleLoadIntents']==500
        assert data['fifoMessages']==100000 and data['fourDeckParityFrames']==16384
        assert data['inFlightShutdown'] and data['duplicateActivationIdempotent']
        assert data['renderAllocations']==data['renderDeletes']==data['pcmDestroyedInRender']==0
        assert data['createdAssets']==data['destroyedAssets']
        result['runs'].append(dict(name=name,executableSha256=sha(exe),result=data))
        print(name,'PASS',data,flush=True)
    dependencies=subprocess.run([str(a.dumpbin.resolve()),'/dependents',str(a.asan_exe.resolve())],capture_output=True,text=True,check=True,timeout=10).stdout
    (out/'asan-dependents.txt').write_text(dependencies)
    assert 'clang_rt.asan_dynamic-x86_64.dll' in dependencies
    runtime=a.asan_runtime_directory/'clang_rt.asan_dynamic-x86_64.dll';assert runtime.is_file()
    digest=sha(a.dsp_exe);evidence=[]
    for path in a.dsp_evidence:
        data=json.loads(path.read_text());assert data['status']=='PASS' and data['executableSha256']==digest
        evidence.append(dict(path=path.resolve().as_posix(),sha256=sha(path),cases=data.get('cases',0)))
    result.update(status='PASS',asanRuntimeSha256=sha(runtime),dspResearchSha256=digest,reusedDspCases=sum(row['cases']for row in evidence),
                  reusedDspEvidence=evidence,dspTestsRerun=False,
                  allocationObservationScope='Instrumented C++ global new/delete (including aligned) and PCM destructors; not a complete OS/C allocator profile')
except Exception as error:result['error']=str(error);raise
finally:(out/'result.json').write_text(json.dumps(result,indent=2))
