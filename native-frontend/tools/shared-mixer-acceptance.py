"""Exercise actual native shared mixer and silent-gated programme recordings.

Tracks are local generated fixtures; this does not test transfer or shared
transport/timeline alignment. Run from the native worktree root.
"""
import argparse,array,ctypes,json,math,os,pathlib,shutil,struct,subprocess,tempfile,time
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);a=p.parse_args();exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);root=pathlib.Path.cwd()
service=subprocess.Popen([str(exe.parent/'node.exe'),str(root/'native-frontend/tools/room-test-service.mjs')],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=(out/'service.log').open('w'),creationflags=subprocess.CREATE_NO_WINDOW)
clients={};commands={};marks={};evidence={}
def wait(f,seconds=12):
 end=time.monotonic()+seconds
 while time.monotonic()<end:
  try:
   value=f()
   if value:return value
  except (FileNotFoundError,PermissionError,json.JSONDecodeError):pass
  time.sleep(.025)
 raise AssertionError('Timed out waiting for shared mixer evidence')
def report(name):
 end=time.monotonic()+2
 while True:
  try:return json.loads((out/(name+'.json')).read_text(encoding='utf-8'))
  except (FileNotFoundError,PermissionError,json.JSONDecodeError):
   if time.monotonic()>end:raise
   time.sleep(.005)
def state(name):return report(name)['session']
def values(name):return {e['path']:e['value'] for e in state(name)['controls']}
def stamp(name,path):return next(e for e in state(name)['controls'] if e['path']==path)
def command(name,cmd):
 rows=commands[name];rows.append({'id':len(rows)+1,'command':cmd});dest=out/(name+'.commands.json');tmp=dest.with_suffix('.tmp');tmp.write_text(json.dumps(rows));end=time.monotonic()+2
 while True:
  try:os.replace(tmp,dest);return
  except PermissionError:
   if time.monotonic()>end:raise
   time.sleep(.025)
def ui(name,path,value):command(name,{'t':'ui-control','path':path,'value':value})
def same(expected,names=('a','b')):return all(all(abs(values(name).get(k,-1)-v)<1e-9 for k,v in expected.items()) for name in names)
def frames(name):return report(name)['recordingReport']['acceptedFrames']
def launch(name,mode,code=None):
 config=out/(name+'.config.json');config.write_text(json.dumps({'service':url,'mode':mode,'code':code,'name':name,'peer':name*4,'durationMs':30000 if name!='c' else 25000}));commands[name]=[]
 env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(name+'-profile'))};clients[name]=subprocess.Popen([str(exe),'--shared-mixer-probe',str(config),str(out/(name+'.json'))],env=env,creationflags=subprocess.CREATE_NO_WINDOW)
 wait(lambda:report(name).get('ready') and report(name).get('recording') and state(name)['phase']=='joined');print('ready',name,flush=True)
def window(name,label,start,end):marks.setdefault(name,{})[label]=(start,end)
kernel=ctypes.WinDLL('kernel32',use_last_error=True);kernel.OpenProcess.argtypes=[ctypes.c_uint,ctypes.c_bool,ctypes.c_uint];kernel.OpenProcess.restype=ctypes.c_void_p;kernel.WaitForSingleObject.argtypes=[ctypes.c_void_p,ctypes.c_uint];kernel.CloseHandle.argtypes=[ctypes.c_void_p]
def leave(name):
 handle=kernel.OpenProcess(0x100000,False,state(name)['networkProcessId']);assert handle,'Cannot observe owned networking helper'
 try:command(name,{'t':'disconnect'});assert kernel.WaitForSingleObject(handle,3000)==0,'Room leave retained a networking process'
 finally:kernel.CloseHandle(handle)
 wait(lambda:not state(name)['networkWorkerRunning'])
try:
 url=json.loads(service.stdout.readline())['url'];launch('a','host');code=state('a')['room'];launch('b','join',code)
 wait(lambda:state('a')['compatiblePeers']==state('b')['compatiblePeers']==1 and state('b')['clockSynced']);assert len(values('a'))==len(values('b'))==24
 base={n:frames(n) for n in ('a','b')};time.sleep(.7)
 for n in base:window(n,'baseline',base[n]+9600,frames(n))
 zero={f'ch{i}.fader':0 for i in range(4)}
 for path,v in zero.items():ui('a',path,v)
 wait(lambda:same(zero));start={n:frames(n) for n in base};time.sleep(.8)
 for n in base:window(n,'closed-faders',start[n]+9600,frames(n))
 command('a',{'t':'monitor','field':'master','value':0});command('a',{'t':'monitor','field':'phones','value':.2});command('a',{'t':'monitor','field':'mix','value':.8});command('a',{'t':'monitor','field':'cue','deck':0,'on':True})
 restored={f'ch{i}.fader':.7 for i in range(4)}
 for path,v in restored.items():ui('b',path,v)
 wait(lambda:same(restored));wait(lambda:report('a')['master']==0 and abs(report('a')['phonesLevel']-.2)<1e-9 and abs(report('a')['phonesMix']-.8)<1e-9);start={n:frames(n) for n in base};time.sleep(.8)
 for n in base:window(n,'restored-master-local-zero',start[n]+9600,frames(n))
 assert abs(report('b')['master']-.8)<1e-9 and not any(report('b')['privateCue']) and abs(report('b')['phonesLevel']-.7)<1e-9 and report('b')['phonesMix']==0
 expected={}
 for i in range(4):
  for field,value in [('trim',.6),('eqHi',.25),('eqMidHi',.35),('eqLo',.45),('color',.55),('fader',.4)]:expected[f'ch{i}.{field}']=value;ui('a',f'ch{i}.{field}',value)
 wait(lambda:same(expected));evidence['clockWhilePaired']={n:state(n) for n in base};print('four-deck mixer converged',flush=True)
 at=state('a')['sessionNow']+100
 command('a',{'t':'control','path':'ch2.eqHi','value':.2,'at':at});command('b',{'t':'control','path':'ch2.eqHi','value':.8,'at':at});wait(lambda:same({'ch2.eqHi':.8}));assert stamp('a','ch2.eqHi')['peer']==stamp('b','ch2.eqHi')['peer']=='bbbb'
 at=state('a')['sessionNow']+300
 command('a',{'t':'control','path':'ch0.eqLo','value':.8,'at':at});command('b',{'t':'control','path':'ch0.eqLo','value':.6,'at':at-50});command('a',{'t':'control','path':'ch0.eqLo','value':.2,'at':at-100});wait(lambda:same({'ch0.eqLo':.6}));evidence['clockStepConflict']={n:stamp(n,'ch0.eqLo') for n in base}
 command('b',{'t':'reconnect'});wait(lambda:state('b')['phase']=='reconnecting');ui('a','ch1.trim',.77);wait(lambda:state('b')['phase']=='joined' and state('b')['compatiblePeers']==1 and same({'ch1.trim':.77}));print('reconnect repaired controls',flush=True)
 before=stamp('b','ch0.eqLo');offset=state('b')['offsetMs'];command('a',{'t':'handoff','peer':'bbbb'});wait(lambda:state('b')['authority']=='bbbb' and state('a')['authority']=='bbbb');assert stamp('b','ch0.eqLo')==before and abs(state('b')['offsetMs']-offset)<.1
 leave('a');wait(lambda:state('b')['peers']==0);launch('c','join',code);wait(lambda:state('c')['compatiblePeers']==1 and values('c')==values('b'));assert stamp('c','ch0.eqLo')==before
 leave('b');wait(lambda:state('c')['authority']=='cccc');assert stamp('c','ch0.eqLo')==before;ui('c','ch0.fader',.91);wait(lambda:abs(values('c')['ch0.fader']-.91)<1e-9);print('authority succession preserved winning metadata',flush=True)
 evidence['networkAtAcceptance']={n:state(n) for n in clients};evidence['markers']=marks;(out/'events.json').write_text(json.dumps(evidence,indent=2))
 for name,proc in clients.items():assert proc.wait(timeout=40)==0,(name,proc.returncode)
 audioRows={}
 for name in clients:
  r=report(name);assert r['status']=='CAPTURED' and not r['errors'] and r['mainsPeak']<1e-8,r
  raw=(out/(name+'.wav')).read_bytes();assert raw[:4]==b'RIFF';at=12;chunks={}
  while at+8<=len(raw):key,size=struct.unpack_from('<4sI',raw,at);chunks[key]=raw[at+8:at+8+size];at+=8+size+(size&1)
  fmt,channels,rate,_,_,bits=struct.unpack_from('<HHIIHH',chunks[b'fmt ']);assert fmt in (3,65534) and channels==2 and rate==48000 and bits==32
  samples=array.array('f');samples.frombytes(chunks[b'data']);assert all(math.isfinite(v) for v in samples);n=len(samples)//2;rr=r['recordingReport'];assert rr['status']=='PASS' and rr['acceptedFrames']==rr['writtenFrames']==n and rr['droppedFrames']==0
  measurements={}
  for label,(start,end) in marks.get(name,{}).items():
   assert end-start>10000;(measurements[label])=math.sqrt(sum(x*x for x in samples[start*2:end*2])/(2*(end-start)))
  if measurements:
   assert measurements['baseline']>1e-4 and measurements['closed-faders']<measurements['baseline']*.001,measurements
   assert .94<measurements['restored-master-local-zero']/measurements['baseline']<1.06,measurements
  audioRows[name]={'frames':n,'droppedFrames':0,'rms':measurements}
 result={'status':'PASS','nativeClients':3,'clockPolicy':'Differentially tested separately; four-timestamp sampling and native scheduled mixer controls active here','checks':['24 shared mixer controls across four decks','simultaneous edits / tie-break','clock-step ordering conflict','reconnect fact repair','host handoff retains offset and stamps','new join restores all controls','host succession preserves winning metadata','private monitor state stays local; stereo CUE guard retained','independent actual programme WAVs track shared faders','leaving stops the network worker while native audio continues'],
         'audio':audioRows,'scope':'Same Windows PC, isolated application relay, locally generated tracks playing independently, native speaker gates hold=0/mainOut=0; no audible playback','musicalTimelineShared':False,'trackTransferTested':False,'WANTested':False}
 (out/'result.json').write_text(json.dumps(result,indent=2));print(json.dumps(result,indent=2))
finally:
 for proc in clients.values():
  if proc.poll() is None:proc.kill();proc.wait(timeout=5)
 # Only paths reported by these now-exited owned probe processes are eligible.
 # Original audio files and other applications' temporary directories are not.
 for name in clients:
  try:
   temporary=pathlib.Path(report(name).get('temporaryDirectory',''));expectedParent=pathlib.Path(tempfile.gettempdir()).resolve()
   if temporary.is_dir() and not temporary.is_symlink() and temporary.name.startswith('SyzygyNative-') and temporary.resolve().parent==expectedParent:shutil.rmtree(temporary)
  except (OSError,ValueError):pass
 if service.poll() is None:
  service.stdin.close()
  try:service.wait(timeout=5)
  except subprocess.TimeoutExpired:service.kill();service.wait(timeout=5)
