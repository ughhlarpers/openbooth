"""Windows-only finite probe of one hash-pinned, device-free native score routine.

Maps the PE without running its entry point or resolving imports. Only the
inspected pure numeric score body is invoked, with guarded in-range buffers.
Never call an engine constructor, render entry, import thunk, or panic branch.
Run as a separate process with an outer timeout. This is research, not an app
engine-loading path and not a supported extension ABI.
"""
import argparse
import ctypes as c
import hashlib
import json
import math
import os
import pathlib
import random

PIN = 'b51973375012e3370bdcbfa638c4898dae86e36ec43b34300fbaad1d1e2f368f'
ENTRY = 0x4a360

class Closure(c.Structure):
    _fields_ = [('window',c.POINTER(c.c_int64)),('samples',c.POINTER(c.c_float)),
                ('length',c.c_uint64),('reference',c.POINTER(c.c_double)),
                ('stride',c.POINTER(c.c_double)),('desired',c.POINTER(c.c_double)),
                ('referenceRms',c.POINTER(c.c_double)),('reach',c.POINTER(c.c_double))]

def main():
    p=argparse.ArgumentParser()
    p.add_argument('--engine',required=True,type=pathlib.Path)
    p.add_argument('--out',required=True,type=pathlib.Path)
    a=p.parse_args()
    assert os.name=='nt' and c.sizeof(c.c_void_p)==8, 'Windows x64 only'
    out=a.out.resolve();out.mkdir(parents=True,exist_ok=False)
    data=a.engine.read_bytes();digest=hashlib.sha256(data).hexdigest()
    assert digest==PIN, 'Unrecognized engine; fixed offsets must never be reused for other binaries'
    assert c.sizeof(Closure)==64
    assert [getattr(Closure,name).offset for name,_ in Closure._fields_]==list(range(0,64,8))
    k=c.WinDLL('kernel32',use_last_error=True)
    k.LoadLibraryExW.argtypes=[c.c_wchar_p,c.c_void_p,c.c_uint32];k.LoadLibraryExW.restype=c.c_void_p
    k.FreeLibrary.argtypes=[c.c_void_p];k.FreeLibrary.restype=c.c_int
    # DONT_RESOLVE_DLL_REFERENCES: no CRT/app startup, imports, device backend,
    # sockets, or worker construction. Valid score paths contain no calls.
    module=k.LoadLibraryExW(str(a.engine.resolve()),None,1)
    if not module:raise c.WinError(c.get_last_error())
    result=dict(status='FAIL',engineSha256=digest,routineRva=hex(ENTRY),
                scope='Actual numeric routine executed from immutable PE mapping with no entry point/import resolution. Not actual engine playback, a supported ABI, full DSP parity, or a live-device test.',
                deviceOpened=False,entryPointCalled=False,rows=[])
    try:
        score=c.WINFUNCTYPE(c.c_double,c.POINTER(Closure),c.c_int64)(module+ENTRY)
        rng=random.Random(21405)
        count=16000
        buffers={
            'tone':(c.c_float*count)(*(math.sin(2*math.pi*440*i/48000) for i in range(count))),
            'noise':(c.c_float*count)(*(rng.uniform(-1,1) for _ in range(count))),
            'quiet':(c.c_float*count)(*(1e-7*math.sin(2*math.pi*660*i/48000) for i in range(count))),
            'silence':(c.c_float*count)(),
        }
        maximum=0
        for kind,samples in buffers.items():
            for trackRate,outputRate in [(24000,24000),(24000,48000),(44100,48000),(48000,44100),(96000,48000)]:
                for windowCount in [0,1,17,round(.015*outputRate)]:
                    reference=5000.125;desired=5100.375;stride=trackRate/outputRate;reach=round(.0125*trackRate)
                    window=c.c_int64(windowCount);ref=c.c_double(reference);des=c.c_double(desired);ratio=c.c_double(stride);distance=c.c_double(reach)
                    energy=1e-9
                    for i in range(windowCount):energy+=float(samples[int(reference+i*stride)])**2
                    rms=c.c_double(math.sqrt(energy))
                    closure=Closure(c.pointer(window),samples,count,c.pointer(ref),c.pointer(ratio),c.pointer(des),c.pointer(rms),c.pointer(distance))
                    for shift in [-reach,-7,0,7,reach]:
                        # Guard every exact index before crossing the native ABI.
                        indices=[(int(reference+i*stride),int(desired+shift+i*stride)) for i in range(windowCount)]
                        assert all(0<=x<count and 0<=y<count for x,y in indices)
                        dot=0.;candidateEnergy=1e-9
                        for x,y in indices:
                            sample=float(samples[y]);dot+=float(samples[x])*sample;candidateEnergy+=sample*sample
                        expected=dot/(math.sqrt(candidateEnergy)*rms.value)-.02*abs(shift)/reach
                        actual=score(c.byref(closure),shift)
                        error=abs(actual-expected)
                        assert math.isfinite(actual) and error<1e-12,(kind,trackRate,outputRate,windowCount,shift,actual,expected)
                        maximum=max(maximum,error)
                        result['rows'].append(dict(kind=kind,trackRate=trackRate,outputRate=outputRate,window=windowCount,shift=shift,actual=actual,expected=expected,error=error))
        assert len(result['rows'])==400
        result.update(status='PASS',comparisons=len(result['rows']),maximumAbsoluteScoreError=maximum,tolerance=1e-12)
    finally:
        k.FreeLibrary(module)
        (out/'result.json').write_text(json.dumps(result,indent=2))
    print(json.dumps({key:value for key,value in result.items() if key!='rows'},indent=2))

if __name__=='__main__':main()
