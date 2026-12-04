"""Passive Windows counters for ordinary isolated startup, with PERF closed.

No audio/MIDI is activated. Only the child app PID is sampled; descendant
processes are listed separately by the normal diagnostics acceptance test.
"""
import argparse, ctypes as c, ctypes.wintypes as w, json, os, pathlib, statistics, subprocess, time
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);p.add_argument('--seconds',type=int,default=305);a=p.parse_args()
assert os.name=='nt' and a.seconds>=30
out=a.out.resolve();out.mkdir(parents=True,exist_ok=False)
class Memory(c.Structure):
 _fields_=[('cb',w.DWORD),('PageFaultCount',w.DWORD),('PeakWorkingSetSize',c.c_size_t),('WorkingSetSize',c.c_size_t),('QuotaPeakPagedPoolUsage',c.c_size_t),('QuotaPagedPoolUsage',c.c_size_t),('QuotaPeakNonPagedPoolUsage',c.c_size_t),('QuotaNonPagedPoolUsage',c.c_size_t),('PagefileUsage',c.c_size_t),('PeakPagefileUsage',c.c_size_t),('PrivateUsage',c.c_size_t)]
k=c.WinDLL('kernel32',use_last_error=True);ps=c.WinDLL('psapi',use_last_error=True);u=c.WinDLL('user32',use_last_error=True)
k.OpenProcess.argtypes=[w.DWORD,w.BOOL,w.DWORD];k.OpenProcess.restype=w.HANDLE
k.GetProcessTimes.argtypes=[w.HANDLE,c.POINTER(w.FILETIME),c.POINTER(w.FILETIME),c.POINTER(w.FILETIME),c.POINTER(w.FILETIME)]
ps.GetProcessMemoryInfo.argtypes=[w.HANDLE,c.POINTER(Memory),w.DWORD];k.CloseHandle.argtypes=[w.HANDLE]
callback=c.WINFUNCTYPE(w.BOOL,w.HWND,w.LPARAM);u.EnumWindows.argtypes=[callback,w.LPARAM];u.GetWindowThreadProcessId.argtypes=[w.HWND,c.POINTER(w.DWORD)];u.PostMessageW.argtypes=[w.HWND,w.UINT,w.WPARAM,w.LPARAM];u.GetWindowTextW.argtypes=[w.HWND,w.LPWSTR,c.c_int];u.IsWindowVisible.argtypes=[w.HWND]
proc=subprocess.Popen([str(a.exe.resolve())],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/'profile')},creationflags=subprocess.CREATE_NO_WINDOW)
h=k.OpenProcess(0x0400|0x0010,False,proc.pid);assert h
rows=[];began=time.monotonic();previous=None
def ticks(v):return v.dwLowDateTime+(v.dwHighDateTime<<32)
try:
 while time.monotonic()-began<a.seconds:
  assert proc.poll() is None,'Application exited during idle sample'
  born,ended,kernel,user=(w.FILETIME() for _ in range(4));m=Memory();m.cb=c.sizeof(m)
  assert k.GetProcessTimes(h,c.byref(born),c.byref(ended),c.byref(kernel),c.byref(user))
  assert ps.GetProcessMemoryInfo(h,c.byref(m),c.sizeof(m))
  now=time.monotonic();cpu=ticks(kernel)+ticks(user)
  row=dict(elapsedSeconds=now-began,privateCommittedBytes=m.PrivateUsage,workingSetBytes=m.WorkingSetSize,cpuPercentHostCapacity=None if previous is None else (cpu-previous[1])/1e7/(now-previous[0])*100/os.cpu_count());rows.append(row);previous=now,cpu
  time.sleep(1)
 (out/'samples.json').write_text(json.dumps(rows,indent=2))
 windows=[]
 @callback
 def close(hwnd,_):
  pid=w.DWORD();u.GetWindowThreadProcessId(hwnd,c.byref(pid))
  if pid.value==proc.pid:
   title=c.create_unicode_buffer(512);u.GetWindowTextW(hwnd,title,512);windows.append(dict(title=title.value,visible=bool(u.IsWindowVisible(hwnd))))
   if title.value.startswith('OpenBooth Native Development') and u.IsWindowVisible(hwnd):u.PostMessageW(hwnd,0x0010,0,0)
  return True
 u.EnumWindows(close,0);(out/'windows.json').write_text(json.dumps(windows,indent=2));assert proc.wait(timeout=20)==0
 def summary(start,end):
  group=[r for r in rows if start<=r['elapsedSeconds']<=end];cpu=[r['cpuPercentHostCapacity'] for r in group if r['cpuPercentHostCapacity'] is not None]
  return dict(samples=len(group),privateCommittedMiBMedian=statistics.median(r['privateCommittedBytes']/1048576 for r in group),workingSetMiBMedian=statistics.median(r['workingSetBytes']/1048576 for r in group),cpuPercentHostCapacityMean=statistics.mean(cpu),cpuPercentHostCapacityMedian=statistics.median(cpu),cpuPercentHostCapacityMax=max(cpu))
 result=dict(status='PASS',pid=proc.pid,logicalProcessors=os.cpu_count(),durationSeconds=rows[-1]['elapsedSeconds'],earlyIdle=summary(2,30),lateIdle=summary(max(2,a.seconds-30),a.seconds),scope='Ordinary fresh-profile Windows GUI, PERF closed; no audio/MIDI opened or room joined. Root app PID only. Private commit and working set are separate, never added. CPU normalized to logical host capacity; external one-second sampling.',raw=rows)
 (out/'result.json').write_text(json.dumps(result,indent=2));print(json.dumps({k:v for k,v in result.items() if k!='raw'},indent=2))
finally:
 k.CloseHandle(h)
 if proc.poll() is None:proc.terminate();proc.wait(timeout=5)
