"""Actual native load -> analysis transfer -> decode/upload -> shared transport.

Two isolated clients, silent hardware gates; no physical listening/WAN claim.
"""
import argparse,array,base64,hashlib,json,math,os,pathlib,shutil,struct,subprocess,tempfile,time,wave
from concurrent.futures import ThreadPoolExecutor
from urllib.request import ProxyHandler, Request, build_opener
from programme_feed_fixture import capture_stereo_pcm
from canonical_wave_fixture import canonical_wave
p=argparse.ArgumentParser()
p.add_argument('--exe',required=True,type=pathlib.Path)
p.add_argument('--out',required=True,type=pathlib.Path)
p.add_argument('--source-software',action='store_true')
p.add_argument('--measured-callback',action='store_true',help='Use measured callback-entry timestamps with the software audio sink')
p.add_argument('--direct',action='store_true',help='Require direct peers in the source software test, with loopback signaling and no STUN')
p.add_argument('--retry-transfer',action='store_true',help='Interrupt and retry the first transfer in the source software test')
first_encoding=p.add_mutually_exclusive_group()
first_encoding.add_argument('--mp3-encoder',type=pathlib.Path,help='Use FFmpeg to encode the synthetic first track as MP3')
first_encoding.add_argument('--m4a-encoder',type=pathlib.Path,help='Use FFmpeg to encode an M4A fixture, then test a lossless WAV copy over the existing room protocol')
first_encoding.add_argument('--m4a-room-load',type=pathlib.Path,help='Use FFmpeg to encode an M4A and load the original in the room')
p.add_argument('--stream-decoder',type=pathlib.Path,help='Use this FFmpeg executable to verify independent local feeds during shared playback')
p.add_argument('--crossfader',action='store_true',help='Check shared post-fader programme routing in both recordings')
p.add_argument('--legacy-crossfader-peer',type=pathlib.Path,help='Check bypass with an earlier source-only desktop as guest')
a=p.parse_args()
measured_callback=a.measured_callback
if measured_callback and (not a.source_software or a.legacy_crossfader_peer):
 p.error('--measured-callback requires two current source-only clients')
if a.direct and not a.source_software:p.error('--direct requires --source-software')
if a.retry_transfer and not a.source_software:p.error('--retry-transfer requires --source-software')
if a.stream_decoder and not a.source_software:p.error('--stream-decoder requires --source-software')
if a.crossfader and not a.source_software:p.error('--crossfader requires --source-software')
m4a_encoder=a.m4a_encoder or a.m4a_room_load
load_original_m4a=bool(a.m4a_room_load)
if m4a_encoder and (os.name!='nt' or not a.source_software or a.legacy_crossfader_peer):
 p.error('M4A acceptance requires two current Windows source-only clients')
if a.legacy_crossfader_peer and not a.crossfader:p.error('--legacy-crossfader-peer requires --crossfader')
crossfader_check=a.crossfader
legacy_guest=a.legacy_crossfader_peer.resolve(strict=True) if a.legacy_crossfader_peer else None
retry_transfer=a.retry_transfer
stream_decoder=a.stream_decoder.resolve(strict=True) if a.stream_decoder else None
exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);root=pathlib.Path(__file__).resolve().parents[2]
source=out/'native-analysis-track.wav';data=array.array('h')
for i in range(24000*24):
 t=i/24000;phase=t%.5;kick=.6*math.exp(-phase*35)*math.sin(2*math.pi*100*t)
 data.extend((int(25000*(kick+.06*math.sin(2*math.pi*440*t))),int(25000*(kick+.06*math.sin(2*math.pi*660*t)))))
with wave.open(str(source),'wb') as f:f.setnchannels(2);f.setsampwidth(2);f.setframerate(24000);f.writeframes(data.tobytes())
reference=source
canonical=None
if a.mp3_encoder:
 source=reference.with_suffix('.mp3')
 subprocess.run([str(a.mp3_encoder.resolve(strict=True)),'-nostdin','-v','error','-i',str(reference),
                 '-c:a','libmp3lame','-b:a','128k',str(source)],check=True,timeout=30)
if m4a_encoder:
 encoded=reference.with_suffix('.m4a')
 subprocess.run([str(m4a_encoder.resolve(strict=True)),'-nostdin','-v','error','-i',str(reference),
                 '-c:a','aac','-b:a','128k',str(encoded)],check=True,timeout=30)
 source=out/'m4a-canonical.wav'
 canonical=canonical_wave(exe,encoded,source)
source_software,direct=a.source_software,a.direct
windows=os.name=='nt'
process_flags=subprocess.CREATE_NO_WINDOW if windows else 0
node=exe.parent/('node.exe' if windows else 'node')
if source_software and (exe.parent/('syzygy-engine-x64.exe' if windows else 'syzygy-engine')).exists():
 raise ValueError("Use an isolated source-only build")
identity=hashlib.sha256(source.read_bytes()).hexdigest();override=out/'b-profile/SyzygyNativePreview/grids-v1'/f'{identity}.json';override.parent.mkdir(parents=True);override.write_text(json.dumps({'bpm':90,'origin':.75,'variable':False,'beats':[]}))
service=subprocess.Popen([str(node),str(root/'native-frontend/tools/room-test-service.mjs'),*(['--metrics'] if a.direct else [])],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=(out/'service.log').open('w'),creationflags=process_flags)
clients={};commands={};evidence={}
def report(name):
 end=time.monotonic()+2
 while True:
  try:return json.loads((out/(name+'.json')).read_text(encoding='utf-8'))
  except (FileNotFoundError,PermissionError,json.JSONDecodeError):
   if time.monotonic()>end:raise
   time.sleep(.005)
def state(name):return report(name)['session']
def deck(name,i=0):return report(name)['decks'][i]
def wait(predicate,seconds=14):
 end=time.monotonic()+seconds
 while time.monotonic()<end:
  try:
   v=predicate()
   if v:return v
  except (FileNotFoundError,PermissionError,json.JSONDecodeError):pass
  time.sleep(.025)
 raise AssertionError('Timed out waiting for native shared track evidence')
def command(name,c):
 rows=commands[name];rows.append({'id':len(rows)+1,'command':c});dest=out/(name+'.commands.json');tmp=dest.with_suffix('.tmp');tmp.write_text(json.dumps(rows));end=time.monotonic()+2
 while True:
  try:os.replace(tmp,dest);return
  except PermissionError:
   if time.monotonic()>end:raise
   time.sleep(.025)
def launch(name,mode,code=None):
 config=out/(name+'.config.json');config.write_text(json.dumps({'service':url,'mode':mode,'code':code,'peer':name*4,'name':name,'durationMs':40000,'sharedTracks':True,**({'sourceSoftware':True,'sourceDirect':direct,'sourceMeasuredCallback':measured_callback} if source_software else {})}));commands[name]=[]
 runtime=legacy_guest if name=='b' and legacy_guest else exe
 environment={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(name+'-profile'))}
 if canonical is not None and (not load_original_m4a or name!='a'):environment['SYZYGY_DISABLE_MEDIA_FOUNDATION']='1'
 clients[name]=subprocess.Popen([str(runtime),'--shared-mixer-probe',str(config),str(out/(name+'.json'))],env=environment,creationflags=process_flags)
 wait(lambda:report(name).get('audioReady') and report(name).get('recording') and state(name)['phase']=='joined')
def capture_marks(playing=True):
 marks={}
 for name in clients:
  info=report(name)
  assert info['recording'] and info['decks'][0]['nativePlaying']==playing
  marks[name]={'frame':info['recordingReport']['acceptedFrames'],'position':info['decks'][0]['position']}
 return marks
def set_fx(author,path,value):
 command(author,{'t':'fx-control','path':path,'value':value})
 wait(lambda:all(report(n)['fxControls'][path]==value for n in clients))
def verify_shared_crossfader():
 def set_control(author,path,value):
  command(author,{'t':'control','path':path,'value':value})
  wait(lambda:all(any(fact['path']==path and fact['value']==value
                      for fact in state(n)['controls']) for n in clients))
 def record_window():
  time.sleep(.12)
  start=capture_marks()
  time.sleep(.25)
  return start,capture_marks()
 assert report('b')['privateCue'][0] and not report('a')['privateCue'][0]
 if legacy_guest:
  for path,value in [('ch0.xfassign',0),('xf.pos',1)]:
   command('a',{'t':'control','path':path,'value':value})
   wait(lambda:any(fact['path']==path and fact['value']==value for fact in state('a')['controls']))
  return {'legacy bypass':record_window()}
 set_control('a','ch0.xfassign',0)
 set_control('b','xf.pos',1)
 muted=record_window()
 set_control('a','ch0.xfassign',1)
 through=record_window()
 set_control('b','ch0.xfassign',2)
 set_control('a','xf.pos',0)
 muted_other_side=record_window()
 set_control('b','xf.pos',1)
 restored=record_window()
 set_control('a','ch0.xfassign',1)
 set_control('a','xf.pos',.5)
 assert report('b')['privateCue'][0] and not report('a')['privateCue'][0]
 return {'A muted':muted, 'through':through, 'B muted':muted_other_side, 'B open':restored}
def verify_independent_streams():
 def feed(name):
  return report(name)['programmeOutput']
 def set_feed(name,action):
  command(name,{'t':'programme-output','action':action})
 paths={n:[out/f'{n}-stream.f32'] for n in clients}
 for name in clients:
  set_feed(name,'start')
 wait(lambda:all(feed(n)['enabled'] and feed(n)['loopbackOnly'] and feed(n)['rate']==48000
                 and feed(n)['channels']==2 for n in clients))
 urls={name:feed(name)['url'] for name in clients}
 assert len(set(urls.values()))==2
 with ThreadPoolExecutor(max_workers=2) as decoders:
  pending=[decoders.submit(capture_stereo_pcm,stream_decoder,urls[n],paths[n][0],process_flags)
           for n in clients]
  wait(lambda:all(feed(n)['connected'] for n in clients))
  evidence['roomTransportDuringStreams']={n:state(n)['transportPath'] for n in clients}
  for capture in pending:capture.result()
  wait(lambda:all(not feed(n)['connected'] for n in clients))
  after_stop=out/'b-stream-after-a-stop.f32'
  pending_b=decoders.submit(capture_stereo_pcm,stream_decoder,urls['b'],after_stop,process_flags)
  wait(lambda:feed('b')['connected'])
  set_feed('a','stop')
  wait(lambda:not feed('a')['enabled'] and feed('b')['connected'])
  pending_b.result()
  paths['b'].append(after_stop)
 assert all(report(n)['recording'] and deck(n)['nativePlaying'] for n in clients)
 set_feed('b','stop')
 wait(lambda:all(not feed(n)['enabled'] for n in clients))
 return paths
def verify_shared_pitch_effect():
 depth=report('a')['fxControls']['fx.depth']
 set_fx('a','fx.select',12)
 set_fx('a','fx.depth',1)
 set_fx('a','fx.time',1)
 set_fx('a','fx.on',1)
 time.sleep(.25)
 shifted_begin=capture_marks()
 time.sleep(.6)
 shifted_end=capture_marks()
 set_fx('b','fx.on',0)
 set_fx('b','fx.depth',depth)
 return shifted_begin,shifted_end
def verify_shared_brake():
 set_fx('a','fx.select',13)
 set_fx('a','fx.beats',.25)
 set_fx('a','fx.time',.5)
 set_fx('a','fx.on',1)
 time.sleep(.4)
 braked_begin=capture_marks()
 time.sleep(.55)
 braked_end=capture_marks()
 set_fx('b','fx.on',0)
 time.sleep(.25)
 released_begin=capture_marks()
 time.sleep(.55)
 released_end=capture_marks()
 for name in clients:
  assert braked_end[name]['position']-braked_begin[name]['position']>.2, 'Vinyl Brake paused a shared deck'
 return {'braked':(braked_begin,braked_end),'released':(released_begin,released_end)}
def verify_shared_mobius():
 depth=report('a')['fxControls']['fx.depth']
 set_fx('a','fx.select',16)
 set_fx('a','fx.depth',.5)
 set_fx('a','fx.on',1)
 time.sleep(.2)
 sweep=capture_marks(playing=False)
 time.sleep(.3)
 sweep_end=capture_marks(playing=False)
 set_fx('b','fx.on',0)
 time.sleep(.2)
 quiet=capture_marks(playing=False)
 time.sleep(.25)
 quiet_end=capture_marks(playing=False)
 set_fx('b','fx.depth',depth)
 return {'sweep':(sweep,sweep_end),'quiet':(quiet,quiet_end)}
def local_service_traffic():
 request=Request(url+'/v1/metrics',headers={'Authorization':'Bearer '+service_bootstrap['metricsToken']})
 with build_opener(ProxyHandler({})).open(request,timeout=3) as response:
  return json.load(response)['traffic']
def capture_direct_setup(label):
 snapshots={}
 for name in clients:
  snapshots[name]={'phase':state(name)['phase'],'path':state(name)['transportPath'],'setup':None}
  command(name,{'t':'transport-evidence'})
 end=time.monotonic()+2
 while time.monotonic()<end and any(row['setup'] is None for row in snapshots.values()):
  for name,row in snapshots.items():
   observed=report(name)
   if observed['commandId']==len(commands[name]):
    row['setup']=(observed.get('transportEvidence') or {}).get('directSetup')
  if any(row['setup'] is None for row in snapshots.values()):time.sleep(.025)
 (out/f'direct-setup-{label}.json').write_text(json.dumps(snapshots,indent=2))
def confirm_direct(label):
 def both_connected():
  states={name:state(name) for name in clients}
  return states if all(s['phase']=='joined' and s['transportPath']=='direct' for s in states.values()) else None
 try:
  confirmed=wait(both_connected)
 except AssertionError:
  try:
   capture_direct_setup(label)
  except (OSError,KeyError,ValueError): pass
  raise
 if label=='beforeTransfer':capture_direct_setup(label)
 evidence.setdefault('directPath',{})[label]={name:{
  'path':s['transportPath'],'rttMs':s['rttMs'],'jitterMs':s['jitterMs']
 } for name,s in confirmed.items()}
def sample_alignment(label,seconds=1):
 rows=[];until=time.monotonic()+seconds
 while time.monotonic()<until:
  ra,rb=report('a'),report('b');a,b=ra['decks'][0],rb['decks'][0];at=max(a['sessionAtPosition'],b['sessionAtPosition']);pa=a['position']+(at-a['sessionAtPosition'])*a['rate']/1000;pb=b['position']+(at-b['sessionAtPosition'])*b['rate']/1000
  raw_at_a=ra['session']['sessionNow']+(a['rawHostNs']-ra['nativeNowNs'])/1e6;raw_at_b=rb['session']['sessionNow']+(b['rawHostNs']-rb['nativeNowNs'])/1e6;raw_at=max(raw_at_a,raw_at_b);raw_a=a['rawPosition']+(raw_at-raw_at_a)*a['rate']/1000;raw_b=b['rawPosition']+(raw_at-raw_at_b)*b['rate']/1000
  rows.append({'rawAt':raw_at,'rawA':raw_a,'rawB':raw_b,'rawDifferenceMs':(raw_a-raw_b)*1000,'rawSampleAgeA':ra['session']['sessionNow']-raw_at_a,'rawSampleAgeB':rb['session']['sessionNow']-raw_at_b,'at':at,'a':pa,'b':pb,'differenceMs':(pa-pb)*1000,'messageA':report('a')['message'],'messageB':report('b')['message'],'nativeAnchorErrorA':a['position']-(a['anchorPos']+(a['nativeNs']-a['anchorNs'])*1e-9*a['rate']),'nativeAnchorErrorB':b['position']-(b['anchorPos']+(b['nativeNs']-b['anchorNs'])*1e-9*b['rate'])});time.sleep(.1)
 assert all('Deck timing report differs' not in r['messageA'] and 'Deck timing report differs' not in r['messageB'] for r in rows),rows
 evidence[label]=rows;return max(abs(r['differenceMs']) for r in rows)
try:
 service_bootstrap=json.loads(service.stdout.readline())
 url=service_bootstrap['url'];assert url.startswith('http://127.0.0.1:')
 launch('a','host');launch('b','join',state('a')['room']);wait(lambda:state('b')['clockSynced'] and state('a')['compatiblePeers']==1)
 if direct:
  confirm_direct('beforeTransfer')
  transfer_before=local_service_traffic()
 if retry_transfer:
  command('b',{'t':'simulate-receive-failure','deck':0})
  wait(lambda:report('b')['commandId']==len(commands['b']))
 command('a',{'t':'load','deck':0,'source':str(encoded if load_original_m4a else source)})
 if retry_transfer:
  wait(lambda:deck('b')['retryVisible'] and 'Interrupted receiving fixture' in deck('b')['status'])
  evidence['failedFirstTransfer']=deck('b')
  journal_keys=('deckFacts','cueFacts','gridFacts')
  journals={key:state('b')[key] for key in journal_keys}
  command('b',{'t':'capture-booth'})
  wait(lambda:(out/'b-booth.png').is_file() and report('b')['commandId']==len(commands['b']))
  command('b',{'t':'retry-transfer','deck':0})
  wait(lambda:deck('b')['ready'] and not deck('b')['retryVisible'])
  assert all(state('b')[key]==journals[key] for key in journal_keys)
  evidence['retriedFirstTransfer']=deck('b')
 wait(lambda:deck('a')['ready'] and deck('b')['ready'] and deck('a')['identity']==deck('b')['identity']==identity,20)
 a,b=deck('a'),deck('b');assert a['analysisWorker'] and not b['analysisWorker'] and b['sharedAnalysis'],(a,b)
 assert a['analysisHash']==b['analysisHash'] and a['waveBytes']==b['waveBytes']>0 and a['gridBpm']==b['gridBpm']>0 and a['gridOrigin']==b['gridOrigin'] and b['gridBpm']!=90,(a,b)
 evidence['prepared']={n:deck(n) for n in clients}
 if direct:
  confirm_direct('afterTransfer')
  after=local_service_traffic()
  evidence['firstTransferTraffic']={k:after[k]-transfer_before[k] for k in after}
  evidence['firstTransferTraffic']['audioFileBytes']=source.stat().st_size
  assert evidence['firstTransferTraffic']['binaryRelayPayloadBytes']==0,evidence['firstTransferTraffic']
 if direct or crossfader_check:
  command('b',{'t':'monitor','field':'cue','deck':0,'on':True})
  wait(lambda:report('b')['privateCue'][0] and not report('a')['privateCue'][0])
 command('a',{'t':'play','deck':0});wait(lambda:all(deck(n)['nativePlaying'] for n in clients));time.sleep(.5);difference=sample_alignment('steady',1.2)
 if crossfader_check:
  evidence['crossfaderWindows']=verify_shared_crossfader()
 if stream_decoder:
  stream_paths=verify_independent_streams()
 if source_software:
  evidence['pitchEffectWindow']=verify_shared_pitch_effect()
  evidence['vinylBrakeWindows']=verify_shared_brake()
 command('b',{'t':'play','deck':0});wait(lambda:all(not deck(n)['nativePlaying'] for n in clients));time.sleep(.2);assert abs(deck('a')['position']-deck('b')['position'])<.01
 if source_software:evidence['mobiusWindows']=verify_shared_mobius()
 command('a',{'t':'seek','deck':0,'position':5.5});wait(lambda:all(abs(deck(n)['position']-5.5)<.005 for n in clients))
 command('b',{'t':'play','deck':0});wait(lambda:all(deck(n)['nativePlaying'] for n in clients));command('a',{'t':'rate','deck':0,'value':1.05});wait(lambda:all(abs(deck(n)['rate']-1.05)<1e-8 for n in clients));time.sleep(.5);difference=max(difference,sample_alignment('pitch',1))
 command('b',{'t':'reconnect'});wait(lambda:state('b')['phase']=='reconnecting');wait(lambda:state('b')['phase']=='joined' and state('b')['compatiblePeers']==1)
 if direct:confirm_direct('afterReconnect')
 time.sleep(.5);difference=max(difference,sample_alignment('reconnected',1))
 before_restart=state('a')['deckFacts'];command('b',{'t':'restart-audio'});wait(lambda:not report('b')['audioReady']);wait(lambda:report('b')['audioReady'] and deck('b')['ready'] and deck('b')['nativePlaying']);time.sleep(.5);difference=max(difference,sample_alignment('audioRestart',.8));assert state('a')['deckFacts']==before_restart
 if direct:
  confirm_direct('afterAudioRestart')
  command('a',{'t':'handoff','peer':'bbbb'})
  wait(lambda:all(state(n)['authority']=='bbbb' and state(n)['clockSynced'] and deck(n)['nativePlaying'] for n in clients))
  confirm_direct('afterHandoff')
  difference=max(difference,sample_alignment('handoff',1))
  assert report('b')['privateCue'][0] and not report('a')['privateCue'][0]
 evidence['maximumNativeDifferenceMs']=difference;assert difference<25,('Native alignment difference',difference)
 command('a',{'t':'play','deck':0});wait(lambda:all(not deck(n)['nativePlaying'] for n in clients));command('a',{'t':'unload','deck':0});wait(lambda:all(not deck(n)['identity'] for n in clients))
 # Prepared cue metadata and same-file personal-library isolation.
 prepared={'prepared':True,'bpm':128.,'firstBeatSec':.25,'key':'6A','title':'Prepared shared track','artist':'Acceptance','variable':False,'beats':[],'threeBand':base64.b64encode(bytes([30,60,90])*100).decode(),'rgb':'','hotCues':[{'hotCue':1,'timeSec':1.25,'comment':'Intro','color':{'r':12,'g':34,'b':56}}]}
 command('a',{'t':'load','deck':0,'source':str(source),'preparation':prepared});wait(lambda:all(deck(n)['ready'] and deck(n)['gridBpm']==128 for n in clients))
 shared_stamp=state('a')['deckFacts'];bank_before={n:deck(n) for n in clients};assert all(deck(n)['cueA']==1.25 and deck(n)['cueLabelA']=='Intro' and deck(n)['cueColorA']==0xff0c2238 for n in clients)
 personal={**prepared,'bpm':90.,'firstBeatSec':.75,'hotCues':[]};command('b',{'t':'load','deck':0,'source':str(source),'preparation':personal});time.sleep(.3);wait(lambda:deck('b')['ready'] and deck('b')['gridBpm']==128 and deck('b')['cueA']==1.25);assert state('a')['deckFacts']==shared_stamp
 command('b',{'t':'hot','deck':0,'slot':0});wait(lambda:all(deck(n)['nativePlaying'] for n in clients));time.sleep(.4);difference=max(difference,sample_alignment('preparedCue',.7));command('a',{'t':'play','deck':0});wait(lambda:all(not deck(n)['nativePlaying'] for n in clients))
 changed=out/'second-track.wav';payload=bytearray(reference.read_bytes());payload[-1]^=1;changed.write_bytes(payload);second_identity=hashlib.sha256(payload).hexdigest()
 command('a',{'t':'load','deck':1,'source':str(source),'preparation':{**prepared,'bpm':132.}});command('a',{'t':'load','deck':1,'source':str(changed),'preparation':{**prepared,'bpm':134.}})
 wait(lambda:all(deck(n,1)['ready'] and deck(n,1)['identity']==second_identity and deck(n,1)['gridBpm']==134 for n in clients));evidence['preparedCueBank']=bank_before;evidence['rapidReplacement']={n:deck(n,1) for n in clients};assert difference<25
 command('a',{'t':'play','deck':1});wait(lambda:all(deck(n,1)['nativePlaying'] for n in clients));before={n:deck(n,1)['position'] for n in clients}
 command('a',{'t':'load','deck':2,'source':str(changed),'preparation':{**prepared,'bpm':134.}});command('b',{'t':'load','deck':3,'source':str(source),'preparation':{**prepared,'bpm':136.}})
 wait(lambda:all(deck(n,d)['ready'] for n in clients for d in range(4)));time.sleep(.5)
 assert all(deck(n,1)['nativePlaying'] and deck(n,1)['position']>before[n]+.3 for n in clients), 'Same-bundle load interrupted an existing deck'
 assert all(deck(n,2)['analysisHash']==deck(n,1)['analysisHash'] and deck(n,3)['gridBpm']==90 and deck(n,3)['gridOrigin']==.75 for n in clients)
 evidence['fourDecks']={n:report(n)['decks'] for n in clients};command('a',{'t':'play','deck':1});wait(lambda:all(not deck(n,1)['nativePlaying'] for n in clients))
 for d in range(4):command('a',{'t':'unload','deck':d})
 wait(lambda:all(not deck(n,d)['identity'] for n in clients for d in range(4)))
 (out/'events.json').write_text(json.dumps(evidence,indent=2))
 exit_codes={name:proc.wait(timeout=42) for name,proc in clients.items()}
 failed_clients={name:code for name,code in exit_codes.items() if code!=0}
 if failed_clients:
  raise RuntimeError(f'Native booth exited before successful acceptance: {failed_clients}')
 audio={}
 for name in clients:
  r=report(name);assert not source_software or (r['sourceSoftware'] and not r['audioDeviceOpened'] and not r['engineSimulation']);assert r['status']=='CAPTURED' and not r['errors'] and r['mainsPeak']==0 and r['nativeServoDropped']==0 and sum(s['snaps'] for s in r['servo'])==0,r
  if measured_callback: assert r['sourceMeasuredCallback'] is True and r['nativeServoSamples']>0
  issued=[row for row in r['nativeProtocol'] if row['direction']=='sent']
  assert issued and all(row['frameAnchor']>0 and row['frameAnchorHostNs']>0 for row in issued),issued
  if source_software:
   launches=[row['message'] for row in issued if row['message'].get('t')=='transport' and row['message'].get('playing') and 'at_ns' in row['message']]
   assert launches and all(command.get('immediate') is False for command in launches), 'Shared source launches must preserve late placement compensation'
  evidence[name+'-nativePlacementReadiness']=issued
  if name=='b':
   cold=next(row for row in issued if row['epoch']==2 and row['message'].get('t')=='transport' and row['message']['deck']==0 and row['message']['playing']);assert cold['frameAnchor']>0 and cold['message']['ramp'];evidence['coldRestartPlacement']=cold
  raw=(out/(name+'.wav')).read_bytes();at=12;chunks={}
  while at+8<=len(raw):key,size=struct.unpack_from('<4sI',raw,at);chunks[key]=raw[at+8:at+8+size];at+=8+size+(size&1)
  samples=array.array('f');samples.frombytes(chunks[b'data']);assert all(math.isfinite(v) for v in samples);rms=math.sqrt(sum(v*v for v in samples)/len(samples));assert rms>1e-4
  assert r['recordingReport']['droppedFrames']==0 and r['recordingReport']['acceptedFrames']==r['recordingReport']['writtenFrames']==len(samples)//2
  audio[name]={'rms':rms,'frames':len(samples)//2,'messageLoop':r['messageLoop']}
  if crossfader_check:
   measured={}
   for mode,(starts,ends) in evidence['crossfaderWindows'].items():
    start,end=starts[name]['frame'],ends[name]['frame']
    segment=samples[2*start:2*end]
    assert end-start>=7200 and len(segment)==2*(end-start),(name,mode,start,end)
    peak=max(map(abs,segment))
    assert peak<1e-6 if mode.endswith('muted') else peak>.01,(name,mode,peak)
    measured[mode]={'frames':len(segment)//2,'peak':peak}
   audio[name]['crossfader']=measured
  if stream_decoder:
   clips=[]
   for path in stream_paths[name]:
    clip=path.read_bytes()
    offset=chunks[b'data'].find(clip)
    assert offset>=0 and offset%8==0,(name,path.name,'Stream does not match the independent recording')
    programme=array.array('f');programme.frombytes(clip)
    clip_rms=math.sqrt(math.fsum(x*x for x in programme)/len(programme))
    assert math.isfinite(clip_rms) and clip_rms>.001
    clips.append({'file':path.name,'frames':len(clip)//8,'offsetInRecordingFrames':offset//8,'rms':clip_rms})
   audio[name]['streams']=clips
  if source_software:
   begin,end=(mark[name]['frame'] for mark in evidence['pitchEffectWindow'])
   assert end-begin>=24000,(name,begin,end)
   def tone_amplitude(side,hz):
    segment=samples[2*begin+side:2*(begin+24000):2]
    assert len(segment)==24000
    step=math.tau*hz/48000
    real=sum(x*math.cos(i*step) for i,x in enumerate(segment))
    imag=sum(x*math.sin(i*step) for i,x in enumerate(segment))
    return 2*math.hypot(real,imag)/len(segment)
   channels=[]
   for side,fundamental in enumerate((440,660)):
    original=tone_amplitude(side,fundamental)
    shifted=tone_amplitude(side,2*fundamental)
    assert shifted>.001 and shifted>3*original,(name,side,shifted,original)
    channels.append({'shiftedAmplitude':shifted,'originalAmplitude':original})
   audio[name]['pitchEffect']=dict(frames=24000,channels=channels)
   mobius={}
   for mode,(starts,ends) in evidence['mobiusWindows'].items():
    start,end=starts[name]['frame'],ends[name]['frame']
    segment=samples[2*start:2*end]
    assert end-start>=7200 and len(segment)==2*(end-start),(mode,name,start,end)
    left,right=segment[::2],segment[1::2]
    assert left==right,(mode,name,'Mobius should add the same sweep on both channels')
    mobius[mode]={'frames':len(left),'peak':max(map(abs,left))}
   assert .05<mobius['sweep']['peak']<.4 and mobius['quiet']['peak']<1e-6,mobius
   audio[name]['mobius']=mobius
   brake={}
   for mode,(starts,ends) in evidence['vinylBrakeWindows'].items():
    start,end=starts[name]['frame'],ends[name]['frame']
    segment=samples[2*start:2*end]
    assert end-start>=9600 and len(segment)==2*(end-start),(mode,name,start,end)
    brake[mode]={'frames':len(segment)//2,'peak':max(abs(v) for v in segment)}
   assert brake['braked']['peak']<1e-5 and brake['released']['peak']>.01,brake
   audio[name]['vinylBrake']=brake
 raw_difference=max(abs(row['rawDifferenceMs']) for rows in evidence.values() if isinstance(rows,list) for row in rows if isinstance(row,dict) and 'rawDifferenceMs' in row)
 assert raw_difference<25,('Raw native alignment difference',raw_difference)
 result={'maximumRawNativeDifferenceMs':raw_difference,'status':'PASS','maximumNativeDifferenceMs':difference,'audio':audio,'checks':['actual local fallback analysis','automatic encoded audio + analysis transfer','receiver bypasses analysis worker and local grid override','decoded native upload readiness','both DJs transport and paused seek','shared pitch state and native motion','shared placement waits for actual native render frames','reconnect during playback','local audio restart rejoins unchanged shared timeline','shared unload','prepared cue labels/colors and resolved trigger','same-file personal analysis cannot overwrite shared bank','rapid replacement ignores obsolete load','four shared prepared decks','same-bundle cache reuse preserves another playing deck','independent actual programme recordings'],'scope':('Two source-only desktops / isolated loopback relay / real DSP with software output; local render telemetry mapped to session time' if source_software else 'Two actual native clients on one Windows PC / isolated relay, hold=0/mainOut=0; native telemetry mapped to session time, no recording-start alignment correction'),'servoAttached':all(sum(s['samples'] for s in report(n)['servo'])>0 for n in clients),'WANTested':False,'physicalListeningTested':False}
 if source_software:
  if measured_callback:
   result['scope']='Two native source-only clients with measured callback-entry timing and software audio sinks on one PC'
   result['checks'].append('Measured callback timestamps fed the shared render clock without physical outputs')
  result['checks'].append('both authors control Vinyl Brake, stereo programme stops and resumes while transport advances')
  result['checks'].append('both authors control Pitch, and both recordings contain shifted stereo tones')
  result['checks'].append('Mobius generates a mono sweep in both programme recordings with paused decks and releases to silence')
 if crossfader_check:
  result['checks'].append('the crossfader bypasses both programmes in a room with an older guest' if legacy_guest
                          else 'both DJs control crossfader position and routing, both programmes mute assigned decks at the opposite ends, through remains audible and private CUE stays local')
 if direct:
  result['scope']='Two source-only desktops, native direct data channels and isolated loopback signaling, real DSP with software output'
  result['directPath']=evidence['directPath']
  result['firstTransferTraffic']=evidence['firstTransferTraffic']
  result['checks'].extend(['first automatic track transfer sends no binary data through the relay',
                           'direct path returns after reconnect and survives local audio restart and authority handoff',
                           'private CUE remains local across reconnect and handoff'])
 if source!=reference:
  result['firstTrackFormat']='Float32 WAV from M4A' if canonical is not None else 'MP3'
  result['firstTrackSHA256']=identity
 if canonical is not None:
  result['canonicalWave']=canonical
  result['loadedOriginalM4a']=load_original_m4a
  result['checks'].append('sender M4A decode round-trips through IEEE Float32 WAV sample-for-sample and the guest plays it without Media Foundation')
 if retry_transfer:
  result['checks'].append('transfer failure exposes Retry and recovery preserves shared journals')
 if stream_decoder:
  result['roomTransportDuringStreams']=evidence['roomTransportDuringStreams']
  result['checks'].append('two local streams match their recordings and one DJ can stop streaming independently')
 (out/'events.json').write_text(json.dumps(evidence,indent=2))
 (out/'result.json').write_text(json.dumps(result,indent=2));print(json.dumps(result,indent=2))
except Exception as e:
 (out/'result.json').write_text(json.dumps({'status':'FAIL','error':str(e)},indent=2));(out/'events.json').write_text(json.dumps(evidence,indent=2));raise
finally:
 for proc in clients.values():
  if proc.poll() is None:proc.kill();proc.wait(timeout=5)
 for name in clients:
  try:
   folder=pathlib.Path(report(name)['temporaryDirectory'])
   if folder.is_dir() and not folder.is_symlink() and folder.name.startswith('SyzygyNative-') and folder.resolve().parent==pathlib.Path(tempfile.gettempdir()).resolve():shutil.rmtree(folder)
  except (OSError,ValueError,KeyError):pass
 if service.poll() is None:
  service.stdin.close()
  try:service.wait(timeout=5)
  except subprocess.TimeoutExpired:service.kill();service.wait(timeout=5)
