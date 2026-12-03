"""Exercise the desktop room entry workflow with native playback."""
import argparse,array,base64,json,math,os,pathlib,shutil,struct,subprocess,tempfile,time,wave
from canonical_wave_fixture import canonical_wave
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);p.add_argument('--service');p.add_argument('--rehost-revisions',action='store_true');p.add_argument("--source-software", action="store_true", help="Use the source engine with no audio device");p.add_argument('--m4a-encoder',type=pathlib.Path);a=p.parse_args();exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);root=pathlib.Path(__file__).resolve().parents[2]
source_options = {'sourceSoftware': True, 'sourceDirect': False} if a.source_software else {}
if a.source_software and exe.with_name('syzygy-engine-x64.exe').exists():
 raise ValueError('Use a source-only executable to verify source-engine room transitions')
if a.rehost_revisions and (not a.source_software or a.service):p.error('--rehost-revisions requires local software audio')
if a.m4a_encoder and (os.name!='nt' or not a.source_software or a.service or a.rehost_revisions):
 p.error('--m4a-encoder requires the local two-client Windows source rehearsal')
if a.source_software and a.service:
 if a.service != 'https://rooms.alexspi.nz':
  p.error('--source-software with --service requires the configured public service')
 source_options['sourcePublicRoom'] = True
source=out/'jog-track.wav';samples=array.array('h')
for i in range(24000*90):
 t=i/24000;v=int(16000*(.3*math.sin(2*math.pi*100*t)+.3*math.sin(2*math.pi*1000*t)+.3*math.sin(2*math.pi*6000*t)));samples.extend((v,int(v*.8)))
with wave.open(str(source),'wb') as f:f.setnchannels(2);f.setsampwidth(2);f.setframerate(24000);f.writeframes(samples.tobytes())
canonical=None
if a.m4a_encoder:
 m4a=source.with_suffix('.m4a')
 subprocess.run([str(a.m4a_encoder.resolve(strict=True)),'-nostdin','-v','error','-i',str(source),
                 '-c:a','aac','-b:a','128k',str(m4a)],check=True,timeout=30)
 canonical=canonical_wave(exe,m4a,out/'expected-room.wav')
 source=m4a
prepared={'prepared':True,'bpm':120.,'firstBeatSec':0.,'key':'6A','title':'Jog acceptance','variable':False,'beats':[],'threeBand':base64.b64encode(bytes([30,60,90])*100).decode(),'rgb':'','hotCues':[{'hotCue':1,'timeSec':2.,'comment':'Prepared cue','color':{'r':255,'g':40,'b':20}}]}
service=None if a.service else subprocess.Popen([str(exe.parent/'node.exe'),str(root/'native-frontend/tools/room-test-service.mjs')],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=(out/'service.log').open('w'),creationflags=subprocess.CREATE_NO_WINDOW);clients={};commands={};evidence={}
def report(n):
 end=time.monotonic()+2
 while True:
  try:return json.loads((out/(n+'.json')).read_text(encoding='utf-8'))
  except (OSError,json.JSONDecodeError):
   if time.monotonic()>end:raise
   time.sleep(.005)
def d(n):return report(n)['decks'][0]
def j(n):return report(n)['jogRuntime'][0]
def state(n):return report(n)['session']
def wait(test,seconds=None):
 if seconds is None:seconds=35 if a.service else 10
 end=time.monotonic()+seconds
 while time.monotonic()<end:
  try:
   v=test()
   if v:return v
  except (OSError,json.JSONDecodeError,KeyError,TypeError):pass
  time.sleep(.025)
 raise AssertionError('Timed out waiting for shared grid')
def command(n,*actions):
 for c in actions:
  commands[n].append({'id':len(commands[n])+1,'command':c})
 p=out/(n+'.commands.json');tmp=p.with_suffix('.tmp');tmp.write_text(json.dumps(commands[n]),encoding='utf-8');end=time.monotonic()+2
 while True:
  try:os.replace(tmp,p);return
  except PermissionError:
   if time.monotonic()>end:raise
   time.sleep(.01)
def launch(n,mode,code=None,duration=None):
 if duration is None:duration=60000
 environment={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(n+'-profile'))}
 if canonical:environment['SYZYGY_DISABLE_MEDIA_FOUNDATION']='1'
 config=out/(n+'.config.json');config.write_text(json.dumps({'service':url,'mode':mode,'code':code,'peer':n*4,'name':n,'durationMs':duration,'sharedTracks':True,**source_options}),encoding='utf-8');commands[n]=[];clients[n]=subprocess.Popen([str(exe),'--shared-mixer-probe',str(config),str(out/(n+'.json'))],env=environment,creationflags=subprocess.CREATE_NO_WINDOW);wait(lambda:report(n)['audioReady'] and report(n)['recording'] and state(n)['phase']=='joined')
def line(d,at):
 tr=d['transportAtNow'];return tr['pos']+(max(0,at-tr['at'])/1000*tr['rate'] if tr['playing'] else 0.)
def phase_error(report):
 ds=report['decks'];now=report['session']['sessionNow'];points=[]
 for d in ds[:2]:
  at=now+(d['rawHostNs']-report['nativeNowNs'])/1e6;points.append((d['rawPosition']+(now-at)/1000*d['rate']-d['gridOrigin'])*d['gridBpm']/60)
 return abs((points[0]-points[1]+.5)%1-.5)
def capture(label):evidence[label]={n:report(n) for n in clients}
def master(n,i):return report(n)['decks'][i]['tempoMaster']
def sync(n,i):return report(n)['decks'][i]['syncOn']
def midi(n,i,key,upper=False):command(n,dict(t='midi-button',target='d'+str(i)+'@cdj-3000x:'+key,upperBank=upper))
def sample(label):
 time.sleep(.45);rows=[]
 for _ in range(12):rows.append({n:phase_error(report(n)) for n in ('a','b')});time.sleep(.025)
 evidence[label]=dict(errors=rows,reports={n:report(n) for n in clients});assert max(max(v.values()) for v in rows)<.03,rows
try:
 url=a.service or json.loads(service.stdout.readline())['url'];config=out/'a.config.json';config.write_text(json.dumps(dict(offlineSolo=True,sharedTracks=True,service=url,durationMs=60000 if a.service or a.rehost_revisions else 35000,**source_options)));commands['a']=[];clients['a']=subprocess.Popen([str(exe),'--shared-mixer-probe',str(config),str(out/'a.json')],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/'a-profile')},creationflags=subprocess.CREATE_NO_WINDOW);wait(lambda:report('a')['audioReady'] and report('a')['recording'])
 command('a',dict(t='load',deck=2,source=str(source),preparation=prepared));wait(lambda:report('a')['decks'][2]['ready'] and report('a')['decks'][2]['syncEnabled']);command('a',dict(t='seek',deck=2,position=12.34));command('a',dict(t='sync-master',deck=2));command('a',dict(t='sync-enable',deck=2,on=True));wait(lambda:master('a',2) and sync('a',2));command('a',dict(t='play',deck=2));wait(lambda:report('a')['decks'][2]['nativePlaying'])
 request=dict(service=url,mode='host',peer='aaaa',name='Alpha')
 command('a',dict(t='room-ui',action='host',config=request));wait(lambda:'Pause decks' in report('a')['message']);assert state('a')['networkProcessId']==0 and state('a')['phase']=='offline';capture('activeSoloProtected')
 command('a',dict(t='play',deck=2));wait(lambda:not report('a')['decks'][2]['playing']);command('a',dict(t='seek',deck=2,position=12.34));command('a',dict(t='hot',deck=2,slot=1));command('a',dict(t='cue-button',deck=2,held=True,shift=True));command('a',dict(t='cue-button',deck=2,held=False));command('a',dict(t='auto-loop',deck=2));wait(lambda:report('a')['decks'][2]['loop']['active'] and report('a')['decks'][2]['cueBank'][1] is not None);before=report('a');capture('soloPreparedState')
 if canonical:
  wait(lambda:not report('a')['decks'][2]['nativePlaying'] and
       abs(report('a')['decks'][2]['position']-12.34)<.005)
  before=report('a')
  capture('soloPreparedState')
  command('a',dict(t='room-ui',action='host',config=request),dict(t='room-ui',action='leave'))
  wait(lambda:'Room preparation cancelled' in report('a')['message'] and state('a')['phase']=='offline')
  cancelled=report('a')['decks'][2]
  assert cancelled['identity']==before['decks'][2]['identity'] and state('a')['networkProcessId']==0
  assert cancelled['cueBank']==before['decks'][2]['cueBank'] and cancelled['ready']
  capture('cancelledM4aPreparation')
 command('a',dict(t='room-ui',action='host',config=request));wait(lambda:state('a')['phase']=='joined' and report('a')['decks'][2]['ready'] and master('a',2) and sync('a',2));capture('hostSeeded')
 launch('b','join',state('a')['room'],duration=60000 if a.service or a.rehost_revisions else 26000);wait(lambda:state('b')['clockSynced'] and report('b')['decks'][2]['ready'] and master('b',2) and sync('b',2));capture('guestRecoveredSeed');command('a',dict(t='room-ui',action='snapshot'));wait(lambda:report('a')['roomPanel']['connection']=='Hosting / '+{'direct':'Direct peer','mixed':'Direct + relay'}.get(state('a').get('transportPath'),'Application relay'));assert report('a')['roomPanel']['name']=='Alpha' and not report('a')['roomPanel']['hostEnabled'] and report('a')['roomPanel']['leaveEnabled'];assert state('b')['names'][state('a')['peer']]=='Alpha';prefs=json.loads((out/'a-profile/SyzygyNativePreview/room.json').read_text());assert prefs['name']=='Alpha' and prefs['peer']==state('a')['peer'] and 'code' not in prefs
 for n in clients:
  r=report(n)
  if a.source_software:
   assert r['sourceSoftware'] is True and r['audioDeviceOpened'] is False and r['engineSimulation'] is False
  d=r['decks'][2];assert d['cueBank']==before['decks'][2]['cueBank'];assert d['mainCuePoint']==before['decks'][2]['mainCuePoint'];assert d['loop']==before['decks'][2]['loop'];assert not d['playing']
  if canonical:
   assert d['identity']==canonical['audioIdentity']
   assert abs(d['position']-before['decks'][2]['position'])<.005
   assert d['gridBpm']==before['decks'][2]['gridBpm'] and d['gridOrigin']==before['decks'][2]['gridOrigin']
 command('a',dict(t='room-ui',action='host',config=request));wait(lambda:'Leave the current room' in report('a')['message']);capture('duplicateEntryProtected')
 room=state('a')['room'];command('a',dict(t='room-ui',action='leave'));wait(lambda:state('a')['phase']=='offline' and state('b')['authority']=='bbbb');assert sync('a',2) and master('a',2) and report('a')['recording'];capture('hostLeavesToSolo')
 command('a',dict(t='room-ui',action='join',config={**request,'mode':'join','code':room}));wait(lambda:state('a')['phase']=='joined' and state('a')['clockSynced'] and report('a')['decks'][2]['ready']);capture('soloRejoinsSuccessor')
 command('a',dict(t='room-ui',action='leave'));wait(lambda:state('a')['phase']=='offline');command('a',dict(t='room-ui',action='host',config={**request,'service':'http://127.0.0.1:1'}));wait(lambda:state('a')['phase']=='failed');capture('unreachableService');command('a',dict(t='room-ui',action='leave'));wait(lambda:state('a')['phase']=='offline' and not state('a')['networkWorkerRunning']);assert sync('a',2) and master('a',2) and report('a')['decks'][2]['ready'] and report('a')['recording'];capture('failureReturnsToSolo')
 command('a',dict(t='room-ui',action='close'));wait(lambda:not report('a')['roomPanel']['visible'] and not report('a')['roomPanel']['polling']);capture('hiddenPanelIdle')
 for key in ('master','privateCue','phonesLevel','phonesMix'):assert report('a')[key]==before[key]
 if a.rehost_revisions:
  for i in (0,1):
   command('b',dict(t='load',deck=i,source=str(source),preparation=prepared))
   wait(lambda:report('b')['decks'][i]['ready'])
  command('a',dict(t='room-ui',action='join',config={**request,'mode':'join','code':room}))
  wait(lambda:state('a')['clockSynced'] and all(d['ready'] for d in report('a')['decks'][:2]))
  incoming=report('a')['decks'][:2]
  assert incoming[0]['identity']==incoming[1]['identity'] and incoming[0]['analysisHash']==incoming[1]['analysisHash']
  expected=((123.,.125,'Deck A cue'),(131.,.25,'Deck B cue'))
  def revisions(name):
   return [(d['gridBpm'],d['gridOrigin'],(d['cueBank'][1] or {}).get('comment')) for d in report(name)['decks'][:2]]
  for i,(bpm,origin,comment) in enumerate(expected):
   command('a',dict(t='grid-edit',deck=i,grid=dict(bpm=bpm,origin=origin,variable=False)))
   command('a',dict(t='cue-edit',deck=i,slot=1,cue=dict(timeSec=3.+i,comment=comment,color=dict(r=100,g=200,b=30))))
  wait(lambda:revisions('a')==list(expected) and revisions('b')==list(expected))
  command('a',dict(t='room-ui',action='leave'))
  wait(lambda:state('a')['phase']=='offline' and not state('a')['networkWorkerRunning'])
  assert revisions('a')==list(expected)
  command('a',dict(t='room-ui',action='host',config=request))
  wait(lambda:state('a')['phase']=='joined' and state('a')['room']!=room)
  wait(lambda:report('a')['pendingPublications']==0 and len([f for f in state('a')['deckFacts'] if f['t']=='deck-load' and f['deck'] in (0,1)])>=2)
  wait(lambda:all(d['ready'] for d in report('a')['decks'][:2]))
  capture('retainedRevisionsRehosted')
  hosted=report('a')['decks'][:2]
  assert revisions('a')==list(expected),revisions('a')
  assert hosted[0]['identity']==hosted[1]['identity'] and hosted[0]['analysisHash']!=hosted[1]['analysisHash']
  command('b',dict(t='leave-room'))
  wait(lambda:state('b')['phase']=='offline')
  command('b',dict(t='room-ui',action='join',config={**request,'mode':'join','name':'Beta','code':state('a')['room']}))
  def guest_loaded_revisions():
   decks=report('b')['decks'][:2]
   return state('b')['clockSynced'] and all(d['ready'] and d['analysisHash']==h['analysisHash'] for d,h in zip(decks,hosted))
  wait(guest_loaded_revisions)
  guest=report('b')['decks'][:2]
  assert revisions('b')==list(expected),revisions('b')
  assert [d['analysisHash'] for d in guest]==[d['analysisHash'] for d in hosted]
  assert [d['cueBank'] for d in guest]==[d['cueBank'] for d in hosted]
  capture('guestRecoveredBothRevisions')
 for proc in clients.values():assert proc.wait(timeout=70 if a.service or a.rehost_revisions else 40)==0
 assert not report('b')['errors'];assert len(report('a')['errors'])==1 and 'fetch failed' in report('a')['errors'][0],report('a')['errors'];assert all(report(n)['mainsPeak']==0 for n in clients)
 result=dict(status='PASS',checks=list(evidence),service=url,realPublicService=bool(a.service),sourceSoftware=a.source_software,separateNetworksTested=False,scope=('Two native apps on one Windows PC using real public HTTPS/WSS signaling; actual carrier is in session.transportPath; ' if a.service else 'Two actual native apps and local room service; actual carrier is in session.transportPath; ')+'paused Solo/Host/Leave/Join handlers, prepared cue/loop and SYNC/master seed, succession/rejoin, unreachable-service recovery; '+('source-engine software audio output' if a.source_software else 'muted native output')+'. Actual ordinary Room panel buttons, DJ-name propagation and isolated preference persistence; no physical/WAN acceptance.')
 if canonical:result['canonicalWav']=canonical
 (out/'result.json').write_text(json.dumps(result,indent=2));print(json.dumps(result,indent=2))
except Exception as e:
 (out/'result.json').write_text(json.dumps(dict(status='FAIL',error=str(e)),indent=2));raise
finally:
 (out/'events.json').write_text(json.dumps(evidence,indent=2))
 for proc in clients.values():
  if proc.poll() is None:
   try:proc.wait(timeout=70 if a.service else 40)
   except subprocess.TimeoutExpired:proc.kill();proc.wait(timeout=5)
 if service is not None and service.poll() is None:service.stdin.close();service.wait(timeout=5)
