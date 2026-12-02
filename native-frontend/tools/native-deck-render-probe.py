"""Finite, hash-pinned Windows deck-render research; never a live backend.

Only a manually initialized deck is called from a private PE mapping. Entry
point, constructors, device code and studio objects are never invoked. Selected
CRT math/memory imports are bound in that private image; disk bytes stay intact.
The raw layout is specific to this exact binary. Run in a disposable subprocess.
"""
import argparse
import array
import ctypes as c
import hashlib
import json
import math
import os
import pathlib
import struct

PIN='b51973375012e3370bdcbfa638c4898dae86e36ec43b34300fbaad1d1e2f368f'

class Guarded:
    def __init__(self,size):
        self.storage=c.create_string_buffer(size+128)
        c.memset(c.addressof(self.storage),0xa7,64)
        c.memset(c.addressof(self.storage)+size+64,0xa7,64)
        self.data=(c.c_char*size).from_buffer(self.storage,64)
    def check(self):
        assert self.storage.raw[:64]==b'\xa7'*64 and self.storage.raw[-64:]==b'\xa7'*64,'Native fixture buffer overrun'
    def put(self,offset,kind,value):struct.pack_into('<'+kind,self.data,offset,value)
    def get(self,offset,kind='d'):return struct.unpack_from('<'+kind,self.data,offset)[0]

class Vec(c.Structure):
    _fields_=[('capacity',c.c_uint64),('pointer',c.c_void_p),('length',c.c_uint64)]

def import_slots(data):
    pe=struct.unpack_from('<I',data,0x3c)[0]
    assert data[pe:pe+4]==b'PE\0\0' and struct.unpack_from('<H',data,pe+4)[0]==0x8664
    sectionTable=pe+24+struct.unpack_from('<H',data,pe+20)[0]
    sections=[]
    for i in range(struct.unpack_from('<H',data,pe+6)[0]):
        virtualSize,virtualAddress,rawSize,rawPointer=struct.unpack_from('<IIII',data,sectionTable+i*40+8)
        sections.append((virtualAddress,max(virtualSize,rawSize),rawPointer))
    def offset(rva):
        for address,size,raw in sections:
            if address<=rva<address+size:return raw+rva-address
        raise ValueError('Unmapped import RVA')
    def name(rva):
        at=offset(rva);return data[at:data.index(b'\0',at)].decode('ascii')
    directory=struct.unpack_from('<I',data,pe+24+112+8)[0];at=offset(directory)
    result=[]
    while True:
        original,stamp,chain,dll,iat=struct.unpack_from('<IIIII',data,at);at+=20
        if not any((original,stamp,chain,dll,iat)):break
        index=0
        while True:
            thunk=struct.unpack_from('<Q',data,offset(original or iat)+index*8)[0]
            if not thunk:break
            if not thunk>>63:result.append((name(dll),name(thunk+2),iat+index*8))
            index+=1
    return result

def pending_transport_matrix(module,out,result,rate):
    """Only the already mapped numeric render entry, with no track/audio source."""
    render=c.WINFUNCTYPE(None,c.c_void_p,c.c_void_p,c.c_void_p,c.c_uint64,c.c_void_p,c.c_uint64,c.c_double,c.c_double,c.c_double,c.c_uint64,c.c_void_p)(module+0x65980)
    rows=[]
    for now,due in [(0.,0.),(.1,.2),(.149999999999,0.),(.15,0.),(.150000000001,0.),(.5,0.),(100.15,100.)]:
        for playing in [False,True]:
            for immediate in [False,True]:
                for command_rate in [1.2,-.8,0.,float('nan'),float('inf'),1e-320,-1e-320]:
                    state=Guarded(4096);left=Guarded(128*4);right=Guarded(128*4);events=Guarded(256*40)
                    state.put(0x10,'Q',2);state.put(0x68,'q',-1)
                    for offset,value in [(0x138,0.),(0x140,.25),(0x148,.9),(0x150,1.),(0x158,1.),(0x170,1.)]:state.put(offset,'d',value)
                    state.put(0x2dc,'B',1)
                    state.put(0x110,'d',due);state.put(0x118,'d',2.);state.put(0x120,'d',command_rate)
                    state.put(0x128,'B',int(playing));state.put(0x129,'B',int(immediate));state.put(0x12c,'B',1)
                    event_vec=Vec(256,c.addressof(events.data),0)
                    def invoke(context):
                        event_vec.length=0
                        render(state.data,None,left.data,128,right.data,128,context,float(rate),0.,0,c.byref(event_vec))
                        assert event_vec.length<=256
                        for buffer in [state,left,right,events]:buffer.check()
                        assert bytes(left.data)==bytes(128*4) and bytes(right.data)==bytes(128*4), 'Track-free numeric branch produced audio'
                        return dict(anchorTime=state.get(0x138),anchorPosition=state.get(0x140),rate=state.get(0x148),playing=bool(state.get(0x2dc,'B')),pending=state.get(0x12c,'B')!=2)
                    row=dict(now=now,due=due,position=2.,commandRate=repr(command_rate),playing=playing,immediate=immediate,
                             before=dict(anchorTime=0.,anchorPosition=.25,rate=.9,playing=True,pending=True),observed=invoke(now))
                    if now<due:row['atDue']=invoke(due)
                    rows.append(row)
    result.update(status='PASS',scope='Actual native numeric render pending-transport branch; no track/source/device/entry point, not command parser or full future-event queue',engineSha256=PIN,
                  cases=len(rows),rows=rows,guardsIntact=True,audioSourceRead=False,audioDeviceOpened=False)

def run(a,out,result):
    assert os.name=='nt' and c.sizeof(c.c_void_p)==8,'Windows x64 only'
    binary=a.engine.read_bytes();assert hashlib.sha256(binary).hexdigest()==PIN,'Unrecognized engine'
    assert a.track_rate in range(8000,192001) and a.output_rate in range(8000,192001)
    assert math.isfinite(a.hand) and abs(a.hand)<=7.5
    assert math.isfinite(a.rate) and .5<a.rate<=2
    assert a.jog_frame==-1 or (a.steady and 0<=a.jog_frame<a.output_rate*3 and a.jog_frame%128==0 and a.release_frame>a.jog_frame)
    assert a.release_frame==-1 or (0<=a.release_frame<a.output_rate*3 and a.release_frame%128==0)
    assert math.isfinite(a.loop_start) and math.isfinite(a.loop_end) and a.loop_start>=0 and a.loop_end<=6 and (a.loop_end==0 or a.loop_end>a.loop_start)
    assert a.placement_frame==-1 or (a.steady and a.jog_frame==-1 and a.release_frame==-1 and 0<=a.placement_frame<a.output_rate*3 and a.placement_frame%128==0)
    assert math.isfinite(a.placement_position) and 0<=a.placement_position<=5
    assert math.isfinite(a.placement_rate) and .5<a.placement_rate<=2
    assert math.isfinite(a.placement_lateness) and -.1<=a.placement_lateness<=.2
    assert a.resume_frame==-1 or (a.steady and a.placement_stop and a.resume_frame>a.placement_frame and a.resume_frame<a.output_rate*3 and a.resume_frame%128==0)
    assert not a.cdj_pause or (a.steady and (a.initial_paused or a.placement_stop))
    assert not a.initial_paused or a.steady
    assert not a.placement_stop or (a.steady and a.placement_frame>=0)
    k=c.WinDLL('kernel32',use_last_error=True)
    k.LoadLibraryExW.argtypes=[c.c_wchar_p,c.c_void_p,c.c_uint];k.LoadLibraryExW.restype=c.c_void_p
    k.GetProcAddress.argtypes=[c.c_void_p,c.c_char_p];k.GetProcAddress.restype=c.c_void_p
    k.VirtualProtect.argtypes=[c.c_void_p,c.c_size_t,c.c_uint,c.POINTER(c.c_uint)];k.VirtualProtect.restype=c.c_int
    k.FreeLibrary.argtypes=[c.c_void_p];k.FreeLibrary.restype=c.c_int
    # DONT_RESOLVE_DLL_REFERENCES. No application initialization.
    module=k.LoadLibraryExW(str(a.engine.resolve()),None,1)
    if not module:raise c.WinError(c.get_last_error())
    libraries=[]
    try:
        allowed={'cos','exp','fmod','floor','ceil','sqrt','memset','memcpy','memmove'}
        bound=[]
        for dll,name,iat in import_slots(binary):
            if name not in allowed:continue
            assert dll in ['VCRUNTIME140.dll','api-ms-win-crt-math-l1-1-0.dll']
            library=c.WinDLL(dll,winmode=0x800);libraries.append(library) # system32 only
            address=k.GetProcAddress(library._handle,name.encode());assert address
            destination=module+iat;old=c.c_uint()
            assert k.VirtualProtect(destination,8,4,c.byref(old))
            c.c_void_p.from_address(destination).value=address
            previous=c.c_uint();assert k.VirtualProtect(destination,8,old.value,c.byref(previous))
            bound.append(name)
        assert set(bound)==allowed
        if a.pending_transport:
            pending_transport_matrix(module,out,result,a.output_rate)
            assert hashlib.sha256(a.engine.read_bytes()).hexdigest()==PIN
            return
        assert a.source is not None,'Supply source PCM for deck audio probe'
        state=Guarded(4096)
        state.put(0x10,'Q',2) # no pending loop
        state.put(0x12c,'B',2) # no pending transport
        state.put(0x68,'q',-1) # absent studio object; no construction or calls
        values={0x138:0,0x140:1,0x148:1,0x150:1,0x158:1,0x170:1,0x190:1,
                0x210:math.exp(-1/(.0015*a.output_rate)),0x218:1,0x220:a.hand,
                0x238:1,0x240:1,0x248:1,0x250:.02,0x258:.07,0x2b8:1,0x2c0:-1}
        for offset,value in values.items():state.put(offset,'d',value)
        state.put(0x180,'Q',math.floor(.015*a.output_rate+.5));state.put(0x2dc,'B',int(not a.initial_paused))
        state.put(0x2e3,'B',0 if a.steady else 1);state.put(0x2df,'B',1)
        if a.steady:
            state.put(0x148,'d',a.rate);state.put(0x198,'d',-1);state.put(0x1a0,'d',-1)
        if a.cdj_pause:
            # Native constructor rounds 173.6 ms to output frames. The paused
            # sampler starts a fresh repeat when its signed cursor is negative.
            state.put(0x270,'q',math.floor(.1736*a.output_rate+.5))
            state.put(0x280,'q',-1)
            state.put(0x2e7,'B',1)
        if a.scratch:state.put(0x2e4,'B',1)
        if a.loop_end>0:
            state.put(0x2dd,'B',1);state.put(0x160,'d',a.loop_start);state.put(0x168,'d',a.loop_end)
        frames=a.track_rate*6
        assert a.source.stat().st_size==frames*2*4,'Incorrect source size'
        payload=a.source.read_bytes();source=array.array('f');source.frombytes(payload)
        assert all(math.isfinite(x) for x in source)
        left=(c.c_float*frames)(*source[::2]);right=(c.c_float*frames)(*source[1::2])
        sampleHash=hashlib.sha256(bytes(left)+bytes(right)).hexdigest()
        channels=(Vec*2)(Vec(frames,c.addressof(left),frames),Vec(frames,c.addressof(right),frames))
        ranges=(c.c_uint64*2)(0,frames)
        track=Guarded(256)
        for offset,value in [(0,2),(8,c.addressof(channels)),(0x10,2),(0x18,1),(0x20,c.addressof(ranges)),(0x28,1),(0x38,frames)]:track.put(offset,'Q',value)
        track.put(0x40,'d',a.track_rate)
        l=Guarded(128*4);r=Guarded(128*4);events=Guarded(256*40)
        outL=(c.c_float*128).from_buffer(l.data);outR=(c.c_float*128).from_buffer(r.data)
        eventVec=Vec(256,c.addressof(events.data),0)
        render=c.WINFUNCTYPE(None,c.c_void_p,c.c_void_p,c.c_void_p,c.c_uint64,c.c_void_p,c.c_uint64,c.c_double,c.c_double,c.c_double,c.c_uint64,c.c_void_p)(module+0x65980)
        positions=[];eventCounts={};anchors=[];total=a.output_rate*3
        with (out/'native.f32').open('xb') as file:
            for start in range(0,total,128):
                count=min(128,total-start);eventVec.length=0
                if start==a.placement_frame or start==a.resume_frame:
                    state.put(0x110,'d',start/a.output_rate-a.placement_lateness);state.put(0x118,'d',a.placement_position)
                    state.put(0x120,'d',a.placement_rate);state.put(0x128,'B',int(start==a.resume_frame or not a.placement_stop));state.put(0x129,'B',int(a.placement_immediate));state.put(0x12c,'B',1)
                if start==a.jog_frame:
                    state.put(0x238,'d',state.get(0x140)+(start/a.output_rate-state.get(0x138))*state.get(0x148)*state.get(0x150))
                    state.put(0x218,'d',state.get(0x148)*state.get(0x150));state.put(0x2e3,'B',1);state.put(0x2e5,'B',0)
                if start==a.release_frame:
                    state.put(0x2e3,'B',0);state.put(0x2e5,'B',1)
                    if a.dead_stop:state.put(0x220,'d',0);state.put(0x230,'d',0);state.put(0x218,'d',state.get(0x148)*state.get(0x150))
                if not a.decay_hand and (a.release_frame<0 or start<a.release_frame):state.put(0x228,'d',0)
                render(state.data,track.data,outL,count,outR,count,start/a.output_rate,float(a.output_rate),0.,0,c.byref(eventVec))
                assert eventVec.length<256
                for i in range(eventVec.length):
                    kind=events.data[i*40][0];eventCounts[str(kind)]=eventCounts.get(str(kind),0)+1
                    if kind==1:anchors.append(dict(frame=start,position=events.get(i*40+8),time=events.get(i*40+16)))
                output=array.array('f')
                for i in range(count):
                    assert math.isfinite(outL[i]) and math.isfinite(outR[i]);output.extend((outL[i],outR[i]))
                file.write(output.tobytes())
                positions.append(dict(frame=start+count,position=state.get(0x238),omega=state.get(0x218),bend=state.get(0x230),
                                      jog=bool(state.get(0x2e3,'B')),settling=bool(state.get(0x2e5,'B')),
                                      anchorTime=state.get(0x138),anchorPosition=state.get(0x140),path=state.get(0x2ed,'B'),
                                      rate=state.get(0x148),pending=state.get(0x12c,'B')!=2,playing=bool(state.get(0x2dc,'B')),
                                      stretchRead=state.get(0x198),stretchRaw=state.get(0x1a0),fadeRemaining=state.get(0x1a8,'q')))
                for buffer in (state,track,l,r,events):buffer.check()
        assert sampleHash==hashlib.sha256(bytes(left)+bytes(right)).hexdigest()
        assert hashlib.sha256(a.engine.read_bytes()).hexdigest()==PIN
        result.update(status='PASS',engineSha256=PIN,sourceSha256=hashlib.sha256(payload).hexdigest(),
                      trackRate=a.track_rate,outputRate=a.output_rate,hand=a.hand,scratch=a.scratch,frames=total,channels=2,
                      positions=positions,eventCounts=eventCounts,boundCrtImports=bound,guardsIntact=True,
                      anchors=anchors,releaseFrame=a.release_frame,loopStart=a.loop_start,loopEnd=a.loop_end,
                      steady=a.steady,rate=a.rate,
                      jogFrame=a.jog_frame,deadStop=a.dead_stop,
                      placementFrame=a.placement_frame,placementRate=a.placement_rate,placementLateness=a.placement_lateness,placementImmediate=a.placement_immediate,
                      cdjPause=a.cdj_pause,initialPaused=a.initial_paused,placementStop=a.placement_stop,resumeFrame=a.resume_frame,
                      inputSamplesUnchanged=True,nativePcmSha256=hashlib.sha256((out/'native.f32').read_bytes()).hexdigest())
    finally:k.FreeLibrary(module)

def main():
    p=argparse.ArgumentParser()
    p.add_argument('--engine',required=True,type=pathlib.Path);p.add_argument('--source',type=pathlib.Path)
    p.add_argument('--pending-transport',action='store_true',help='Finite track-free pending landing matrix only')
    p.add_argument('--out',required=True,type=pathlib.Path);p.add_argument('--track-rate',type=int,default=24000)
    p.add_argument('--output-rate',type=int,default=48000);p.add_argument('--hand',type=float,default=1)
    p.add_argument('--scratch',action='store_true')
    p.add_argument('--decay-hand',action='store_true',help='Stop refreshing hand age; exercise the native input-decay path')
    p.add_argument('--release-frame',type=int,default=-1)
    p.add_argument('--loop-start',type=float,default=0);p.add_argument('--loop-end',type=float,default=0)
    p.add_argument('--steady',action='store_true');p.add_argument('--rate',type=float,default=1)
    p.add_argument('--jog-frame',type=int,default=-1);p.add_argument('--dead-stop',action='store_true')
    p.add_argument('--placement-frame',type=int,default=-1);p.add_argument('--placement-position',type=float,default=2)
    p.add_argument('--placement-rate',type=float,default=1.2);p.add_argument('--placement-lateness',type=float,default=0)
    p.add_argument('--placement-immediate',action='store_true')
    p.add_argument('--cdj-pause',action='store_true',help='Use native paused frame repeat instead of vinyl silence')
    p.add_argument('--initial-paused',action='store_true');p.add_argument('--placement-stop',action='store_true');p.add_argument('--resume-frame',type=int,default=-1)
    a=p.parse_args();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False)
    result=dict(status='FAIL',scope='Actual pinned numeric deck-render routine in private mapped PE, manually initialized finite state; no application entry/constructor, studio backend, audio device, mixer, CUE, scheduler, or live-session claim.')
    try:run(a,out,result)
    except Exception as error:result['error']=str(error);raise
    finally:(out/'result.json').write_text(json.dumps(result,indent=2))
    print(json.dumps({key:value for key,value in result.items() if key!='positions'},indent=2))
if __name__=='__main__':main()
