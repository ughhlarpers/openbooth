import argparse,array,base64,hashlib,json,math,os,pathlib,struct,subprocess,sys,time,wave
root=pathlib.Path(__file__).resolve().parents[2];sys.path.insert(0,str(root/'native-frontend/tools'));from collection_fixture import image,write_fixture
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);p.add_argument('--source-software',action='store_true');a=p.parse_args();exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False)
audio=out/'tone.wav';samples=array.array('h')
for i in range(24000*40):samples.extend((int(10000*math.sin(2*math.pi*220*i/24000)),int(8000*math.sin(2*math.pi*330*i/24000))))
with wave.open(str(audio),'wb') as f:f.setnchannels(2);f.setsampwidth(2);f.setframerate(24000);f.writeframes(samples.tobytes())
db=write_fixture(out/'collection-a',audio);db_b=write_fixture(out/'collection-b',audio);clients={};commands={};events={};service=None

def report(n):
 path=out/(n+'.json')
 # A Windows reader can briefly lose access while the probe replaces its snapshot.
 for attempt in range(5):
  try:return json.loads(path.read_text(encoding='utf-8'))
  except (FileNotFoundError,PermissionError,json.JSONDecodeError):
   if attempt<4:time.sleep(.025)
 return {}
def wait(test,seconds=12):
 end=time.monotonic()+seconds
 while time.monotonic()<end:
  try:
   result=test()
   if result:return result
  except (KeyError,TypeError,IndexError,OSError,ValueError):pass
  time.sleep(.025)
 raise AssertionError('Timed out waiting for collection acceptance')
def command(n,data):
 commands[n].append(dict(id=len(commands[n])+1,command=data));target=out/(n+'.commands.json');temporary=target.with_suffix('.tmp');temporary.write_text(json.dumps(commands[n]));os.replace(temporary,target)
 wait(lambda:report(n).get('commandId',0)>=len(commands[n]))
def launch(n,config):
 cfg=out/(n+'.config.json');cfg.write_text(json.dumps(dict(durationMs=60000,sharedTracks=True,sourceSoftware=a.source_software,**config)));commands[n]=[];clients[n]=subprocess.Popen([str(exe),'--shared-mixer-probe',str(cfg),str(out/(n+'.json'))],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(n+'-profile'))},creationflags=subprocess.CREATE_NO_WINDOW);wait(lambda:report(n).get('audioReady') and report(n).get('recording'))
def stamp(label):events[label]={n:report(n) for n in clients}
def library(n):return report(n)['libraryState']
def deck(n,i=0):return report(n)['decks'][i]
def write(db,data):
 temporary=db.with_suffix('.tmp');temporary.write_bytes(data);os.replace(temporary,db)
def bpm_file(db,bpm):
 file=db.parent/'share/ANLZ/track.DAT';data=bytearray(file.read_bytes());tempo=round(bpm*100)
 for i in range(80):
  struct.pack_into('>H',data,12+24+i*8+2,tempo);struct.pack_into('>I',data,12+24+i*8+4,round(i*60000/bpm))
 file.write_bytes(data)
def capture_window(n):
 first=report(n)['recordingReport']['acceptedFrames']
 wait(lambda:report(n)['recordingReport']['acceptedFrames']>=first+12000)
 return first,first+12000
def verify_recorded_windows(n,windows):
 raw=(out/(n+'.wav')).read_bytes()
 offset=12
 while offset+8<=len(raw):
  tag,size=struct.unpack_from('<4sI',raw,offset)
  if tag==b'data':
   pcm=array.array('f')
   pcm.frombytes(raw[offset+8:offset+8+size])
   break
  offset+=8+size+(size&1)
 else:
  raise AssertionError('Programme WAV has no data chunk')
 recording=report(n)['recordingReport']
 assert recording['status']=='PASS' and recording['droppedFrames']==0
 assert len(pcm)//2==recording['acceptedFrames']==recording['writtenFrames']
 for first,last in windows:
  samples=pcm[2*first:2*last]
  assert len(samples)==2*(last-first) and all(math.isfinite(value) for value in samples)
  assert math.sqrt(sum(value*value for value in samples)/len(samples))>.01
try:
 service=subprocess.Popen([str(exe.parent/'node.exe'),str(root/'native-frontend/tools/room-test-service.mjs')],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=(out/'service.log').open('w'),creationflags=subprocess.CREATE_NO_WINDOW)
 url=json.loads(service.stdout.readline())['url']
 launch('a',dict(offlineSolo=True,service=url));command('a',dict(t='library-ui',action='source',root=str(db)));wait(lambda:library('a')['tracks']==2 and library('a')['kind']=='collection');command('a',dict(t='library-ui',action='select',row=0));payload=library('a')['drag'];assert payload['contentId']=='alpha' and payload['trackId']==1;stamp('initialCatalogAndFrozenDrag')
 command('a',dict(t='library-ui',action='hide'));assert not library('a')['watching'];write(db,image(audio,title='Reordered alpha',reverse=True,cue=False));command('a',dict(t='library-ui',action='drop',deck=0,payload=payload));wait(lambda:deck('a')['ready']);assert deck('a')['prepared'] and not deck('a')['analysisWorker'] and deck('a')['waveBytes']==18000 and all(c is None for c in deck('a')['cueBank']);stamp('FrozenContentIdLoadsCorrectTrack')
 command('a',dict(t='ui-control',path='ch0.fader',value=1.0))
 command('a',dict(t='play',deck=0));wait(lambda:deck('a')['nativePlaying'])
 if a.source_software:
  solo_window=capture_window('a')
 else:
  command('a',dict(t='begin-capture'));time.sleep(.25);command('a',dict(t='finish-capture'));assert report('a')['capturedAudio']['rms']>.01
 command('a',dict(t='library-ui',action='show-window'));command('a',dict(t='library-ui',action='show'));wait(lambda:library('a')['rows'][0]['contentId']=='beta' and library('a')['drag'].get('contentId')=='alpha');stamp('VisibleRefreshPreservesSelection')
 baseline=deck('a')['gridBpm'];generation=library('a')['generation'];bpm_file(db,125);write(db,image(audio,title='Live alpha',reverse=True,cue=True));wait(lambda:library('a')['generation']>generation and library('a')['rows'][1]['title']=='Live alpha');assert deck('a')['playing'] and deck('a')['gridBpm']==baseline==120 and all(c is None for c in deck('a')['cueBank']);stamp('LiveCatalogDoesNotChangePlayingGridOrCues')
 command('a',dict(t='play',deck=0));wait(lambda:not deck('a')['playing']);command('a',dict(t='library-ui',action='return',deck=1));wait(lambda:deck('a',1)['ready']);assert deck('a',1)['gridBpm']==125 and not deck('a',1)['analysisWorker'] and deck('a',1)['cueBank'][0]['timeSec']==1;stamp('KeyboardLoadUsesNewPreparedMetadata')
 generation=library('a')['generation'];write(db,image(audio,title='Alpha before delete'));wait(lambda:library('a')['generation']>generation and library('a')['rows'][0]['contentId']=='alpha' and library('a')['drag'].get('contentId')=='alpha');generation=library('a')['generation'];write(db,image(audio,deleted=True));wait(lambda:library('a')['generation']>generation and library('a')['tracks']==1);assert not library('a')['drag'], 'Deleted selection moved to another track';assert deck('a',1)['ready'] and deck('a',1)['gridBpm']==125;stamp('DeletedSelectionDoesNotSelectAnotherTrack')
 command('a',dict(t='library-ui',action='hide'));generation=library('a')['generation'];assert not library('a')['watching'];write(db,image(audio,title='Hidden update',reverse=True));time.sleep(3.3);assert library('a')['generation']==generation;stamp('HiddenLibraryStopsPolling')
 # Shared receivers need the authoritative analysis, not the sender's database.
 command('a',dict(t='enter-room',config=dict(service=url,mode='host',peer='aaaa',name='Collection DJ')));wait(lambda:report('a')['session']['phase']=='joined');launch('b',dict(service=url,mode='join',peer='bbbb',code=report('a')['session']['room']));wait(lambda:deck('b')['ready'] and deck('b',1)['ready'] and report('b')['session']['clockSettled']);assert deck('b')['gridBpm']==120 and deck('b',1)['gridBpm']==125 and all(c is None for c in deck('b')['cueBank']);assert deck('b',1)['cueBank'][0]['timeSec']==1 and deck('b',1)['sharedAnalysis'] and not deck('b',1)['analysisWorker'];stamp('RemoteAnalysisAndCueBanksAreAuthoritative')
 bpm_file(db_b,130);data=bytearray(image(audio));at=6*4096;page=bytes(data[at:at+4096]).replace(b'DB cue',b'B cue!').replace((1000).to_bytes(4,'big'),(1500).to_bytes(4,'big'),1);data[at:at+4096]=page;write(db_b,data)
 command('b',dict(t='library-ui',action='source',root=str(db_b)));wait(lambda:library('b')['tracks']==2)
 command('b',dict(t='midi-button',target='midi:d1.browse'))
 command('b',dict(t='midi-axis',target='midi:library.step',mode='relative-2c',value=1))
 assert library('b')['drag']['contentId']=='alpha', 'Encoder did not select the first result'
 before=deck('b',1)['preflightStarts']
 command('b',dict(t='midi-button',target='midi:library.load'))
 wait(lambda:deck('b',1)['preflightStarts']==before+1 and 'already loaded' in report('b')['message'])
 wait(lambda:deck('b',1)['ready'] and deck('b',1)['sharedAnalysis']);assert deck('b',1)['gridBpm']==125 and deck('a',1)['gridBpm']==125 and deck('b',1)['cueBank'][0]['timeSec']==1 and deck('b',1)['cueBank'][0]['comment']=='DB cue';stamp('MidiLoadPreservesActiveSharedBank')
 command('b',dict(t='ui-control',path='ch1.fader',value=1.0))
 command('b',dict(t='hot',deck=1,slot=0));wait(lambda:deck('a',1)['nativePlaying'] and deck('b',1)['nativePlaying']);stamp('SharedCueTriggerStillPlays')
 if a.source_software:
  shared_windows={n:capture_window(n) for n in clients}
  for n in clients:command(n,dict(t='finish-probe'))
  assert all(proc.wait(timeout=10)==0 for proc in clients.values())
  assert all(report(n)['sourceSoftware'] and not report(n)['audioDeviceOpened'] for n in clients)
  verify_recorded_windows('a',[solo_window,shared_windows['a']])
  verify_recorded_windows('b',[shared_windows['b']])
 else:
  for n in clients:command(n,dict(t='begin-capture'))
  time.sleep(.3)
  for n in clients:command(n,dict(t='finish-capture'))
  assert all(report(n)['capturedAudio']['rms']>.01 and report(n)['capturedAudio']['finite'] for n in clients)
 stamp('SharedProgrammeHasAudio')
 output_scope='software output with no audio device' if a.source_software else 'hardware mains muted'
 (out/'events.json').write_text(json.dumps(events,indent=2));(out/'result.json').write_text(json.dumps(dict(status='PASS',checks=list(events),scope=f'Two native Windows apps with generated collection fixtures, live refresh, frozen drag IDs, keyboard and simulated MIDI, shared authoritative analysis, and nonzero programme. {output_scope}.'),indent=2));print('PASS',len(events))
except Exception as error:
 (out/'events.json').write_text(json.dumps(events,indent=2));(out/'result.json').write_text(json.dumps(dict(status='FAIL',error=str(error),checks=list(events)),indent=2));raise
finally:
 for proc in clients.values():
  if proc.poll() is None:proc.kill();proc.wait(timeout=5)
 if service is not None and service.poll() is None:service.stdin.close();service.wait(timeout=5)
