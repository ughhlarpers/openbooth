"""Native-only file-render acceptance. No audio device or user profile opened."""
import argparse, ctypes, json, math, os, pathlib, struct, subprocess, time, tempfile, wave
from ctypes import wintypes

p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path)
p.add_argument('--track',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path)
a=p.parse_args();a.exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False)
env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/'profile')}
# Each child reports its own directory; other concurrent/user apps are unrelated.
def run(args):
    subprocess.run([str(a.exe),*map(str,args)],env=env,check=True,timeout=200,creationflags=subprocess.CREATE_NO_WINDOW)
def metadata(name):return json.loads((out/name).read_text(encoding='utf-8'))
run(['--capture-render',out/'real.png',a.track.resolve()])
real=metadata('real.json');assert real['loaded'] and not real['audioDeviceOpened'] and not real['chromium'],real
assert not real['cacheHit'],'First run must use an isolated empty cache'
raw=(out/'real.f32').read_bytes();samples=struct.unpack('<'+'f'*(len(raw)//4),raw)
assert len(samples)==48000*8*2 and all(math.isfinite(x) for x in samples)
rms=math.sqrt(sum(x*x for x in samples)/len(samples));assert rms>1e-5
run(['--capture',out/'cached.png',a.track.resolve()])
cached=metadata('cached.json');assert cached['loaded'] and cached['cacheHit'],cached
fixture=out/'four-decks.wav'
with wave.open(str(fixture),'wb') as audio:
    audio.setparams((2,2,24000,0,'NONE','not compressed'))
    for second in range(36):
        pcm=bytearray()
        for i in range(24000):
            t=second+i/24000;beat=t%(60/125)
            sample=.6*math.exp(-beat*95)*math.sin(2*math.pi*90*t)+.08*math.sin(2*math.pi*261.6256*t)
            v=round(sample*32767);pcm.extend(struct.pack('<hh',v,v))
        audio.writeframes(pcm)
run(['--capture-four',out/'four.png',fixture])
four=metadata('four.json');assert four['loadedDecks']==4,four
for report in [real,cached,four]:
    owned=pathlib.Path(report['temporaryDirectory']);assert owned.parent==pathlib.Path(tempfile.gettempdir()) and owned.name.startswith('SyzygyNative-')
    assert not owned.exists(),('Private decoded files retained after process exit',str(owned))

# Separate private committed memory from the resident working set. No sums of
# shared working sets across Chromium helpers; this process has no browser.
class Counters(ctypes.Structure):
    _fields_=[('cb',wintypes.DWORD),('PageFaultCount',wintypes.DWORD)]+[(n,ctypes.c_size_t) for n in
        ['PeakWorkingSetSize','WorkingSetSize','QuotaPeakPagedPoolUsage','QuotaPagedPoolUsage',
         'QuotaPeakNonPagedPoolUsage','QuotaNonPagedPoolUsage','PagefileUsage','PeakPagefileUsage','PrivateUsage']]
kernel=ctypes.WinDLL('kernel32',use_last_error=True);psapi=ctypes.WinDLL('psapi',use_last_error=True)
kernel.OpenProcess.argtypes=[wintypes.DWORD,wintypes.BOOL,wintypes.DWORD];kernel.OpenProcess.restype=wintypes.HANDLE
kernel.GetProcessTimes.argtypes=[wintypes.HANDLE,*([ctypes.POINTER(wintypes.FILETIME)]*4)]
kernel.CloseHandle.argtypes=[wintypes.HANDLE]
psapi.GetProcessMemoryInfo.argtypes=[wintypes.HANDLE,ctypes.POINTER(Counters),wintypes.DWORD]
process=subprocess.Popen([str(a.exe),'--idle-probe',str(out/'idle.json')],env=env,creationflags=subprocess.CREATE_NO_WINDOW)
handle=kernel.OpenProcess(0x410,False,process.pid);assert handle
rows=[];started=time.monotonic()
try:
    while process.poll() is None:
        mem=Counters();mem.cb=ctypes.sizeof(mem)
        if not psapi.GetProcessMemoryInfo(handle,ctypes.byref(mem),mem.cb):break
        values=[wintypes.FILETIME() for _ in range(4)]
        assert kernel.GetProcessTimes(handle,*[ctypes.byref(x) for x in values])
        cpu=sum(((v.dwHighDateTime<<32)|v.dwLowDateTime)/1e7 for v in values[2:])
        rows.append({'elapsedSeconds':time.monotonic()-started,'cpuSeconds':cpu,
            'privateCommitMiB':mem.PrivateUsage/1024**2,'workingSetMiB':mem.WorkingSetSize/1024**2})
        time.sleep(1)
    process.wait(timeout=10);assert process.returncode==0
finally:
    kernel.CloseHandle(handle)
    if process.poll() is None:process.kill();process.wait()
steady=[r for r in rows if r['elapsedSeconds']>=5];assert len(steady)>=15
cpu=(steady[-1]['cpuSeconds']-steady[0]['cpuSeconds'])/(steady[-1]['elapsedSeconds']-steady[0]['elapsedSeconds'])*100
result={'status':'PASS','audioDeviceOpened':False,'realFile':real,'cachedReload':cached,'fourDeckLoadAndRender':four,'temporaryPCMReleasedOnExit':True,
    'render':{'rms':rms,'peak':max(map(abs,samples)),'frames':len(samples)//2},
    'idle':{'sampleSeconds':rows[-1]['elapsedSeconds'],'logicalProcessors':os.cpu_count(),
        'cpuPercentOneCore':cpu,'cpuPercentMachine':cpu/os.cpu_count(),
        'privateCommitMiB':steady[-1]['privateCommitMiB'],'workingSetMiB':steady[-1]['workingSetMiB'],
        'scope':'Empty native preview, not feature-equivalent to the full DJ application','samples':rows}}
(out/'result.json').write_text(json.dumps(result,indent=2),encoding='utf-8');print(json.dumps(result,indent=2))
