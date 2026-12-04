"""Two real native processes, supervised networking helpers, isolated service.

This verifies transport, not shared musical scheduling or remote audio.
"""
import argparse,base64,ctypes,json,os,pathlib,platform,subprocess,time,urllib.request
p=argparse.ArgumentParser();p.add_argument('--exe',type=pathlib.Path,required=True);p.add_argument('--out',type=pathlib.Path,required=True);a=p.parse_args()
exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);root=pathlib.Path(__file__).resolve().parents[2]
windows=os.name=='nt'
node=exe.parent/('node.exe' if windows else 'node')
process_flags=subprocess.CREATE_NO_WINDOW if windows else 0
service=subprocess.Popen([str(node),str(root/'native-frontend/tools/room-test-service.mjs')],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=(out/'service.log').open('w'),creationflags=process_flags)
clients={};commands={};url=None
def wait(predicate,seconds=8):
    end=time.monotonic()+seconds
    while time.monotonic()<end:
        try:
            value=predicate()
            if value:return value
        except (FileNotFoundError,PermissionError,json.JSONDecodeError):pass
        time.sleep(.025)
    raise AssertionError('Timed out waiting for native transport evidence')
def report(name):return json.loads((out/(name+'.json')).read_text(encoding='utf-8'))
def events(name):return report(name).get('events',[])
def state(name,predicate=lambda e:True):
    latest=next((e for e in reversed(events(name)) if e.get('t')=='state'),None)
    return latest if latest and predicate(latest) else None
def command(name,message):
    rows=commands[name];rows.append({'id':len(rows)+1,'command':message});dest=out/(name+'.commands.json');temp=dest.with_suffix('.tmp');temp.write_text(json.dumps(rows),encoding='utf-8')
    end=time.monotonic()+2
    while True:
        try:os.replace(temp,dest);break
        except PermissionError:
            if time.monotonic()>end:raise
            time.sleep(.025)
def launch(name,mode,code=None,duration_ms=20000):
    config=out/(name+'.config.json');config.write_text(json.dumps({'service':url,'mode':mode,'code':code,'name':name,'peer':name*4,'durationMs':duration_ms,'direct':False,'iceServers':[]}),encoding='utf-8')
    commands[name]=[];env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(name+'-profile'))}
    proc=subprocess.Popen([str(exe),'--room-transport-probe',str(config),str(out/(name+'.json'))],env=env,creationflags=process_flags);clients[name]=proc
    wait(lambda:state(name,lambda s:s['phase']=='joined'));return proc
def verify_helper_exit(parent,helper):
    if windows:
        kernel=ctypes.WinDLL('kernel32',use_last_error=True);kernel.OpenProcess.argtypes=[ctypes.c_uint,ctypes.c_bool,ctypes.c_uint];kernel.OpenProcess.restype=ctypes.c_void_p;kernel.WaitForSingleObject.argtypes=[ctypes.c_void_p,ctypes.c_uint];kernel.CloseHandle.argtypes=[ctypes.c_void_p]
        handle=kernel.OpenProcess(0x100000,False,helper);assert handle,'Cannot observe owned helper process'
        try:
            parent.kill();parent.wait(timeout=3)
            assert kernel.WaitForSingleObject(handle,3000)==0,'Networking helper survived parent termination'
        finally:kernel.CloseHandle(handle)
    else:
        def gone():
            try:os.kill(helper,0)
            except ProcessLookupError:return True
            return False
        assert not gone(),'Networking helper exited before parent termination'
        parent.kill();parent.wait(timeout=3)
        wait(gone,3)
try:
    # The fixture writes one bounded bootstrap line immediately; no public host.
    url=json.loads(service.stdout.readline())['url'];assert url.startswith('http://127.0.0.1:')
    launch('a','host');code=state('a')['room'];launch('b','join',code);wait(lambda:state('a',lambda s:'bbbb'in s['peers']))
    payload={'t':'hand','peer':'original-author','seq':42,'at':12345,'value':.7}
    command('b',{'t':'relay','to':'aaaa','data':payload});packet=wait(lambda:next((e for e in events('a') if e.get('t')=='relay'),None));assert packet['from']=='bbbb' and packet['data']==payload
    audio=bytes(i%251 for i in range(200003));command('a',{'t':'binary','to':'bbbb','data':base64.b64encode(audio).decode()});packet=wait(lambda:next((e for e in events('b') if e.get('t')=='binary'),None));assert packet['from']=='aaaa' and base64.b64decode(packet['data'])==audio
    before=len(events('a'));command('a',{'t':'reconnect'});wait(lambda:any(e.get('phase')=='reconnecting' for e in events('a')[before:]));wait(lambda:any(e.get('phase')=='joined' for e in events('a')[before:]));assert state('a')['host']=='aaaa'
    command('a',{'t':'handoff','peer':'bbbb'});wait(lambda:state('a',lambda s:s['host']=='bbbb'));wait(lambda:state('b',lambda s:s['role']=='host'))
    command('a',{'t':'stop'});wait(lambda:state('b',lambda s:'aaaa'not in s['peers']));launch('c','join',code);wait(lambda:state('b',lambda s:'cccc'in s['peers']))
    command('b',{'t':'relay','to':'cccc','data':{'t':'snapshot','peer':'bbbb','decks':[0,1,2,3]}});wait(lambda:any(e.get('t')=='relay' and e['data'].get('t')=='snapshot' for e in events('c')))
    command('b',{'t':'stop'});wait(lambda:state('c',lambda s:s['role']=='host'))
    helper=next(e['processId'] for e in events('c') if e.get('t')=='ready');verify_helper_exit(clients['c'],helper)
    with urllib.request.urlopen(url+'/health',timeout=3) as response:assert json.load(response)['sessionProtocol']==21
    termination = {}
    for name in ('a', 'b'):
        try:
            exit_code = clients[name].wait(timeout=25)
        except subprocess.TimeoutExpired:
            exit_code = None
        termination[name] = {'exitCode': exit_code, 'status': None}
        try:
            termination[name]['status'] = report(name).get('status')
        except (OSError, json.JSONDecodeError) as exc:
            termination[name]['reportError'] = type(exc).__name__
    (out/'graceful-termination.json').write_text(json.dumps(termination, indent=2), encoding='utf-8')
    assert all(row == {'exitCode': 0, 'status': 'CAPTURED'} for row in termination.values()), termination
    for name in clients:
        r=report(name);assert not r['audioDeviceOpened'] and not r['midiDeviceOpened'] and not r['chromium'] and not r['errorObserved'],(name,r)
        assert all(e.get('path')=='relay' for e in r['events'] if e.get('phase')=='joined')
        assert all(not any(k in e for k in ('secret','creator','pkey')) for e in r['events'])
    blocked = launch('d', 'host', duration_ms=5000)
    command('d', {'t': 'stop'})
    wait(lambda: state('d', lambda s: s['phase'] == 'offline'))
    destination = out/'d.json'
    prior_report = out/'d-before-write-failure.json'
    destination.replace(prior_report)
    destination.mkdir()  # Force file replacement to fail at the original path.
    try:
        exit_code = blocked.wait(timeout=9)
    except subprocess.TimeoutExpired:
        exit_code = None
    rejected = {
        'exitCode': exit_code,
        'previousStatus': json.loads(prior_report.read_text(encoding='utf-8')).get('status'),
        'targetIsDirectory': destination.is_dir(),
    }
    (out/'report-write-failure.json').write_text(json.dumps(rejected, indent=2), encoding='utf-8')
    assert rejected == {'exitCode': 1, 'previousStatus': 'RUNNING', 'targetIsDirectory': True}, rejected
    assert all(report(name).get('probeWriterOffUiThread') is True for name in ('a', 'b'))
    result={'status':'PASS','protocol':21,'nativeProcesses':4,'transport':'Authenticated WebSocket application relay; not TURN or direct P2P',
            'checks':['host/join by code','membership and names','authenticated sender / forwarded-author payload preserved','200003 binary bytes exact','identity-preserving reconnect','explicit authority handoff','new join after handoff','authority succession after disconnect','helper exits on native parent crash','service survives DJ clients','failed final report exits with a failure status'],
            'scope':f'Same {platform.system()} computer, isolated ephemeral loopback service; no audio/MIDI devices, shared musical clock/scheduler or public service requests',
            'roomService':url,'sharedPlayback':'NOT IMPLEMENTED by transport acceptance'}
    (out/'result.json').write_text(json.dumps(result,indent=2),encoding='utf-8');print(json.dumps(result,indent=2))
finally:
    for proc in clients.values():
        if proc.poll() is None:proc.kill();proc.wait(timeout=5)
    if service.poll() is None:
        service.stdin.close()
        try:service.wait(timeout=5)
        except subprocess.TimeoutExpired:service.kill();service.wait(timeout=5)
