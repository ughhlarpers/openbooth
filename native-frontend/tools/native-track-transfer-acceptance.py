"""Two actual native clients + helpers; byte-exact encoded audio and analysis.

No audio/MIDI devices or native shared-playback alignment claimed.
"""
import argparse,hashlib,json,math,os,pathlib,struct,subprocess,time,wave
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);p.add_argument('--require-direct',action='store_true');a=p.parse_args()
exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);root=pathlib.Path(__file__).resolve().parents[2]
source=out/'original-track.wav';analysis=out/'original-analysis.json'
cycle=b''.join(struct.pack('<hh',int(12000*math.sin(i*2*math.pi/100)),int(9000*math.sin(i*2*math.pi/80))) for i in range(400))
with wave.open(str(source),'wb') as f:f.setnchannels(2);f.setsampwidth(2);f.setframerate(24000);f.writeframes(cycle*1200)
analysis.write_text(json.dumps({'version':1,'bpm':127.5,'firstBeatSec':.231,'key':'6A','hotCues':[{'index':0,'timeSec':1.231,'label':'Intro'}],'threeBand':'AQID'*40000}),encoding='utf-8')
audio_bytes=source.read_bytes();analysis_bytes=analysis.read_bytes();identity=hashlib.sha256(audio_bytes).hexdigest()
service=subprocess.Popen([str(exe.parent/'node.exe'),str(root/'native-frontend/tools/room-test-service.mjs')],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=(out/'service.log').open('w'),creationflags=subprocess.CREATE_NO_WINDOW)
clients={};commands={}
def report(name):return json.loads((out/(name+'.json')).read_text(encoding='utf-8'))
def events(name):return report(name).get('transferEvents',[])
def state(name):return report(name)['session']
def event(name,t,predicate=lambda e:True):return next((e for e in reversed(events(name)) if e.get('t')==t and predicate(e)),None)
def wait(predicate,seconds=8):
 end=time.monotonic()+seconds
 while time.monotonic()<end:
  try:
   v=predicate()
   if v:return v
  except (FileNotFoundError,PermissionError,json.JSONDecodeError):pass
  time.sleep(.02)
 raise AssertionError('Timed out waiting for native file transfer')
def command(name,message):
 rows=commands[name];rows.append({'id':len(rows)+1,'command':message});dest=out/(name+'.commands.json');temp=dest.with_suffix('.tmp');temp.write_text(json.dumps(rows));end=time.monotonic()+2
 while True:
  try:os.replace(temp,dest);return
  except PermissionError:
   if time.monotonic()>end:raise
   time.sleep(.02)
def launch(name,mode,code=None):
 config=out/(name+'.config.json');config.write_text(json.dumps({'service':url,'mode':mode,'code':code,'name':name,'peer':name*4,'durationMs':12000,'iceServers':[],'transferRoot':str(out/(name+'-transfers'))}))
 commands[name]=[];clients[name]=subprocess.Popen([str(exe),'--shared-deck-state-probe',str(config),str(out/(name+'.json'))],creationflags=subprocess.CREATE_NO_WINDOW,env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(name+'-profile'))})
 return wait(lambda:state(name) if state(name)['phase']=='joined' else None)
try:
 url=json.loads(service.stdout.readline())['url'];assert url.startswith('http://127.0.0.1:');code=launch('a','host')['room'];launch('b','join',code)
 wait(lambda:state('a')['compatiblePeers']==state('b')['compatiblePeers']==1)
 if a.require_direct:wait(lambda:all(state(n).get('transportPath')=='direct' for n in clients))
 carriers={n:state(n).get('transportPath','unreported') for n in clients}
 command('a',{'t':'track-register','source':str(source),'analysis':str(analysis),'identity':identity,'analysisHash':hashlib.sha256(analysis_bytes).hexdigest()});registered=wait(lambda:event('a','track-registered'))
 command('a',{'t':'load','deck':0,'identity':identity,'analysisHash':registered['analysisHash'],'duration':20})
 wait(lambda:report('b')['decks'][0]['load'] and report('b')['decks'][0]['load']['analysisHash']==registered['analysisHash'])
 wanted={'peer':'aaaa','identity':identity,'analysisHash':report('b')['decks'][0]['load']['analysisHash']};command('b',{'t':'track-request',**wanted});received=wait(lambda:event('b','track-ready'))
 assert pathlib.Path(received['source']).read_bytes()==audio_bytes;assert pathlib.Path(received['analysis']).read_bytes()==analysis_bytes
 assert received['receivedBytes']==len(audio_bytes)+len(analysis_bytes) and 0<received['highWaterBytes']<=8*65536
 assert not received['cached'];command('b',{'t':'track-request',**wanted});cached=wait(lambda:event('b','track-ready',lambda e:e['cached']))
 assert cached['receivedBytes']==received['receivedBytes'];assert all(state(name)['binaryFallbackMessages']==0 for name in clients), 'File chunks leaked through native UI JSON/base64'
 command('b',{'t':'track-release','identity':identity,'analysisHash':registered['analysisHash']});wait(lambda:not pathlib.Path(received['source']).exists())
 for name in clients:command(name,{'t':'disconnect'})
 for name in clients:wait(lambda:state(name)['phase']=='offline');wait(lambda:not list((out/(name+'-transfers')).iterdir()))
 assert source.read_bytes()==audio_bytes and analysis.read_bytes()==analysis_bytes
 for name,proc in clients.items():
  assert proc.wait(timeout=16)==0;final=report(name);assert final['status']=='CAPTURED' and not final['errors'] and not final['audioDeviceOpened'] and not final['midiDeviceOpened']
  assert not any(e['t']=='track-error' for e in final['transferEvents']),final
 result={'status':'PASS','nativeClients':2,'audioBytes':len(audio_bytes),'analysisBytes':len(analysis_bytes),'applicationPayloadBytes':received['receivedBytes'],'elapsedMs':received['elapsedMs'],'payloadMiBPerSecond':received['receivedBytes']/2**20/(received['elapsedMs']/1000),'maximumQueuedReceiveBytes':received['highWaterBytes'],'cacheReuseExtraPayloadBytes':cached['receivedBytes']-received['receivedBytes'],'sha256':identity,'checks':['shared load carries the exact analysis digest','exact audio and analysis bytes','SHA256 verified before ready','no file chunks through native UI IPC','repeat request reuses verified pair','release and room stop remove temporary files','original sources preserved'], 'transportPaths':carriers,'scope':'Same Windows PC and isolated loopback room service; generated encoded WAV and opaque analysis fixture; no audio/MIDI devices, analysis application or shared playback alignment','WANTested':False,'analysisAppliedToDeck':False}
 (out/'result.json').write_text(json.dumps(result,indent=2));print(json.dumps(result,indent=2))
except Exception as e:
 (out/'result.json').write_text(json.dumps({'status':'FAIL','error':str(e)},indent=2));raise
finally:
 for proc in clients.values():
  if proc.poll() is None:proc.kill();proc.wait(timeout=5)
 if service.poll() is None:
  service.stdin.close()
  try:service.wait(timeout=5)
  except subprocess.TimeoutExpired:service.kill();service.wait(timeout=5)
