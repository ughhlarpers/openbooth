"""Two actual native clients: failed M4A conversion must preserve a room deck.

The library reader is replaced by a frozen-id test preparation so the test can
make the catalog path missing or misleading while the resolved audio is M4A.
No audio/MIDI devices or shared playback alignment are claimed.
"""
import argparse,base64,hashlib,json,math,os,pathlib,struct,subprocess,time,wave
from canonical_wave_fixture import canonical_wave

p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);p.add_argument('--source-software',action='store_true')
p.add_argument('--valid-m4a',type=pathlib.Path,help='Exercise a valid M4A replacement from the library')
a=p.parse_args()
exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);root=pathlib.Path(__file__).resolve().parents[2]

def wav(name,seconds,base):
    path=out/(name+'.wav');samples=bytearray()
    for i in range(24000*seconds):
        t=i/24000
        v=int(14000*(.4*math.sin(2*math.pi*(base)*t)+.3*math.sin(2*math.pi*(base*2)*t)))
        samples.extend(struct.pack('<hh',v,int(v*.8)))
    with wave.open(str(path),'wb') as f:f.setnchannels(2);f.setsampwidth(2);f.setframerate(24000);f.writeframes(samples)
    return path
original=wav('original',8,110);replacement=wav('replacement',6,220);third=wav('third',7,330)
m4a=out/'resolved-local.m4a';m4a.write_bytes(b'invalid M4A conversion fixture')

def preparation(track,title):
    return {'audio':str(track),'prepared':True,'bpm':124.,'firstBeatSec':.125,'key':'6A','title':title,'variable':False,'beats':[],
        'threeBand':base64.b64encode(bytes([30,60,90])*100).decode(),'rgb':'',
        'hotCues':[{'hotCue':1,'timeSec':1.0,'comment':'Cue A','color':{'r':255,'g':40,'b':20}}]}

usb_root=str(out/'fake-usb')
preparations={'7':{'contentId':'m4a-7','preparation':preparation(m4a,'Resolved local M4A')},
    '8':{'contentId':'wav-8','preparation':preparation(replacement,'Valid replacement')},
    '9':{'contentId':'wav-9','preparation':preparation(third,'Valid superseding replacement')},
    '10':{'contentId':'wav-10','preparation':preparation(out/'no-longer-present.wav','Missing WAV')}}
valid=None
if a.valid_m4a:
    path=a.valid_m4a.resolve(strict=True)
    valid=canonical_wave(exe,path,out/'expected-room.wav')
    preparations['11']={'contentId':'m4a-11','preparation':preparation(path,'Prepared M4A')}
identities={path:hashlib.sha256(path.read_bytes()).hexdigest() for path in (original,replacement,third)}

service=subprocess.Popen([str(exe.parent/'node.exe'),str(root/'native-frontend/tools/room-test-service.mjs')],
    stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=(out/'service.log').open('w'),creationflags=subprocess.CREATE_NO_WINDOW)
clients={};commands={};evidence={}
def report(name):
    end=time.monotonic()+2
    while True:
        try:return json.loads((out/(name+'.json')).read_text(encoding='utf-8'))
        except (OSError,json.JSONDecodeError):
            if time.monotonic()>end:raise
            time.sleep(.005)
def state(name):return report(name)['session']
def deck(name):
    d=report(name)['decks'][0]
    return {key:d[key] for key in ('identity','nativeTrackId','position','transportAtNow','gridBpm','gridOrigin',
        'cueBank','unloadCalls','uploadCalls','publishCalls','preflightStarts','loadSource')}
def events(name):return report(name).get('transferEvents',[])
def wait(predicate,seconds=12):
    end=time.monotonic()+seconds
    while time.monotonic()<end:
        try:
            value=predicate()
            if value:return value
        except (OSError,json.JSONDecodeError,KeyError,TypeError):pass
        time.sleep(.025)
    raise AssertionError('Timed out waiting for two-client room state')
def command(name,message):
    rows=commands[name];rows.append({'id':len(rows)+1,'command':message});dest=out/(name+'.commands.json');temp=dest.with_suffix('.tmp')
    temp.write_text(json.dumps(rows),encoding='utf-8');end=time.monotonic()+2
    while True:
        try:os.replace(temp,dest);return
        except PermissionError:
            if time.monotonic()>end:raise
            time.sleep(.01)
def launch(name,mode,code=None):
    config=out/(name+'.config.json');config.write_text(json.dumps({'service':url,'mode':mode,'code':code,'name':name,
        'peer':name*4,'durationMs':35000,'sharedTracks':True,'deviceFreeIpc':True,
        'sourceSoftware':a.source_software,'sourceDirect':False}),encoding='utf-8')
    environment={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(name+'-profile'))}
    if valid and name=='b':environment['SYZYGY_DISABLE_MEDIA_FOUNDATION']='1'
    commands[name]=[];clients[name]=subprocess.Popen([str(exe),'--shared-mixer-probe',str(config),str(out/(name+'.json'))],
        env=environment,creationflags=subprocess.CREATE_NO_WINDOW)
    wait(lambda:report(name).get('decks') and state(name)['phase']=='joined' and report(name)['audioReady'])
    return state(name)

try:
    url=json.loads(service.stdout.readline())['url'];assert url.startswith('http://127.0.0.1:')
    code=launch('a','host')['room'];launch('b','join',code)
    wait(lambda:state('a')['compatiblePeers']==state('b')['compatiblePeers']==1)

    command('a',{'t':'load','deck':0,'source':str(original),'preparation':preparation(original,'Original room deck')})
    wait(lambda:all(report(n)['decks'][0]['identity']==identities[original] for n in clients))
    wait(lambda:all(report(n)['decks'][0]['nativeTrackId']>0 for n in clients))
    command('a',{'t':'seek','deck':0,'position':2.5})
    wait(lambda:all(abs(report(n)['decks'][0]['position']-2.5)<.05 for n in clients))
    time.sleep(.4)
    before={n:deck(n) for n in clients};before_events={n:len(events(n)) for n in clients}
    assert all(before[n]['gridBpm']==124 and abs(before[n]['gridOrigin']-.125)<1e-9 for n in clients),before
    assert all(before[n]['identity']==identities[original] and before[n]['nativeTrackId']>0 for n in clients),before

    catalog={'tracks':[{'id':7,'contentId':'m4a-7','filePath':'Contents/missing-but-labelled.wav','title':'Mislabelled local M4A'},
        {'id':8,'contentId':'wav-8','filePath':'Contents/missing-replacement.wav','title':'Replacement WAV'},
        {'id':9,'contentId':'wav-9','filePath':'Contents/missing-superseding.wav','title':'Superseding WAV'}]}
    command('a',{'t':'library-catalog','catalog':catalog})
    command('a',{'t':'library-resolve','map':preparations,'root':usb_root})
    command('a',{'t':'library-hold'})
    command('a',{'t':'library-load','deck':0,'root':usb_root,'id':7,'contentId':'m4a-7'})
    wait(lambda:report('a')['decks'][0]['preflightStarts']==before['a']['preflightStarts']+1)
    # The catalogue moves on while the frozen selection resolves. It must not
    # change the selected id/path or let the malformed M4A through.
    command('a',{'t':'library-catalog','catalog':{'tracks':[{**catalog['tracks'][1],'filePath':'Contents/stale-hint.m4a'}]}})
    command('a',{'t':'library-unhold'})
    command('a',{'t':'library-release'})
    wait(lambda:'Cannot prepare M4A for the room' in report('a')['message']);time.sleep(.4)
    after={n:deck(n) for n in clients}
    for n in clients:
        for key in ('identity','nativeTrackId','position','transportAtNow','gridBpm','gridOrigin','cueBank','unloadCalls','uploadCalls','publishCalls','loadSource'):
            assert after[n][key]==before[n][key],(n,key,before[n][key],after[n][key])
        assert len(events(n))==before_events[n]
    scratch=pathlib.Path(report('a')['temporaryDirectory'])
    assert not list(scratch.glob('room-wave*.tmp')) and not list(scratch.glob('room-audio*.wav'))
    evidence['RejectedMalformedM4A']={'status':report('a')['message'],'before':before,'after':after}

    command('a',{'t':'library-load','deck':0,'root':usb_root,'id':10,'contentId':'wav-10'})
    wait(lambda:'no longer available' in report('a')['message'])
    assert all(deck(n)==after[n] for n in clients if n!='a')
    assert all(deck('a')[key]==after['a'][key] for key in after['a'] if key!='preflightStarts')
    assert all(len(events(n))==before_events[n] for n in clients)
    evidence['UnavailableFileRetainsDeck']={n:deck(n) for n in clients}

    command('a',{'t':'library-load','deck':0,'root':usb_root,'id':8,'contentId':'wav-8'})
    wait(lambda:all(report(n)['decks'][0]['identity']==identities[replacement] for n in clients))
    wait(lambda:all(report(n)['decks'][0]['nativeTrackId']>0 for n in clients))
    published=report('a')['decks'][0]['publishCalls'];assert published>before['a']['publishCalls']
    evidence['ValidWavReplacement']={'publishCalls':published,'decks':{n:deck(n) for n in clients}}

    command('a',{'t':'library-hold'})
    held_before={n:deck(n) for n in clients};held_events={n:len(events(n)) for n in clients}
    command('a',{'t':'library-load','deck':0,'root':usb_root,'id':7,'contentId':'m4a-7'})
    wait(lambda:report('a')['decks'][0]['preflightStarts']>=before['a']['preflightStarts']+4)
    time.sleep(.25)
    for n in clients:
        current=deck(n)
        for key in ('identity','nativeTrackId','position','transportAtNow','gridBpm','gridOrigin','cueBank','unloadCalls','uploadCalls','publishCalls','loadSource'):
            assert current[key]==held_before[n][key],(n,key,held_before[n][key],current[key])
        assert len(events(n))==held_events[n]
    command('a',{'t':'library-unhold'})
    command('a',{'t':'library-load','deck':0,'root':usb_root,'id':9,'contentId':'wav-9'})
    command('a',{'t':'library-release'})
    wait(lambda:all(report(n)['decks'][0]['identity']==identities[third] for n in clients))
    assert all(report(n)['decks'][0]['identity']!=identities[original] for n in clients)
    evidence['SupersededPreflight']={'held':held_before,'decks':{n:deck(n) for n in clients}}

    command('a',{'t':'library-hold'})
    cancel_before={n:deck(n) for n in clients};cancel_events={n:len(events(n)) for n in clients}
    command('a',{'t':'library-load','deck':0,'root':usb_root,'id':7,'contentId':'m4a-7'})
    wait(lambda:report('a')['decks'][0]['preflightStarts']>=before['a']['preflightStarts']+6)
    time.sleep(.25)
    for n in clients:
        current=deck(n)
        for key in ('identity','nativeTrackId','position','transportAtNow','gridBpm','gridOrigin','cueBank','unloadCalls','uploadCalls','publishCalls','loadSource'):
            assert current[key]==cancel_before[n][key],(n,key,cancel_before[n][key],current[key])
        assert len(events(n))==cancel_events[n]
    command('a',{'t':'unload','deck':0})
    command('a',{'t':'library-release'})
    wait(lambda:all(not report(n)['decks'][0]['identity'] for n in clients));time.sleep(.5)
    assert all(not report(n)['decks'][0]['identity'] for n in clients)
    evidence['CancelledPreflight']={'before':cancel_before,'decks':{n:deck(n) for n in clients}}

    if valid:
        command('a',{'t':'library-load','deck':0,'root':usb_root,'id':11,'contentId':'m4a-11'})
        wait(lambda:all(report(n)['decks'][0]['ready'] and
                        deck(n)['identity']==valid['audioIdentity'] for n in clients),20)
        prepared={n:report(n)['decks'][0] for n in clients}
        assert all(row['prepared'] and row['cueA']==1.0 and
                   row['gridBpm']==124 and row['gridOrigin']==.125 for row in prepared.values()),prepared
        assert prepared['a']['analysisHash']==prepared['b']['analysisHash']
        evidence['ValidLibraryM4A']={'canonical':valid,'decks':prepared}
        room_copy,=scratch.glob('room-audio*.wav')
        assert hashlib.sha256(room_copy.read_bytes()).hexdigest()==valid['audioIdentity']
        command('a',{'t':'unload','deck':0})
        wait(lambda:all(not deck(n)['identity'] for n in clients) and not room_copy.exists())
        evidence['TemporaryM4aRemovedOnUnload']=True

    for proc in clients.values():assert proc.wait(timeout=40)==0
    for n in clients:
        final=report(n)
        assert final['status']=='CAPTURED' and not final['errors'] and not final['audioDeviceOpened'],final['errors']
        if a.source_software:assert final['sourceSoftware'] and not final['engineSimulation']
    result={'status':'PASS','nativeClients':2,'roomService':url,'checks':list(evidence),'evidence':evidence,
        'scope':'Same Windows PC and isolated loopback room service; frozen library selection with loopback audio mode: '+('source engine software output' if a.source_software else 'simulated audio')+'. No device, WAN or listening claim.'}
    (out/'events.json').write_text(json.dumps(evidence,indent=2))
    (out/'result.json').write_text(json.dumps(result,indent=2));print(json.dumps(result,indent=2))
except Exception as e:
    (out/'result.json').write_text(json.dumps({'status':'FAIL','error':str(e),'evidence':evidence},indent=2));raise
finally:
    for proc in clients.values():
        if proc.poll() is None:proc.kill();proc.wait(timeout=5)
    if service.poll() is None:
        service.stdin.close()
        try:service.wait(timeout=5)
        except subprocess.TimeoutExpired:service.kill();service.wait(timeout=5)
