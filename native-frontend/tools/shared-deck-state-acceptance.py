"""Real native shared load/transport metadata over an isolated application relay.

No audio or MIDI devices. This is not native playback/alignment acceptance.
"""
import argparse,json,os,pathlib,subprocess,time,urllib.request
p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path);a=p.parse_args()
exe=a.exe.resolve();out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);root=pathlib.Path(__file__).resolve().parents[2]
service=subprocess.Popen([str(exe.parent/'node.exe'),str(root/'native-frontend/tools/room-test-service.mjs')],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=(out/'service.log').open('w'),creationflags=subprocess.CREATE_NO_WINDOW)
clients={};commands={};evidence={}
def report(name):return json.loads((out/(name+'.json')).read_text(encoding='utf-8'))
def state(name):return report(name)['session']
def decks(name):return report(name)['decks']
def wait(predicate,seconds=10):
 end=time.monotonic()+seconds
 while time.monotonic()<end:
  try:
   v=predicate()
   if v:return v
  except (FileNotFoundError,PermissionError,json.JSONDecodeError):pass
  time.sleep(.025)
 raise AssertionError('Timed out waiting for shared deck metadata')
def command(name,c):
 rows=commands[name];rows.append({'id':len(rows)+1,'command':c});dest=out/(name+'.commands.json');tmp=dest.with_suffix('.tmp');tmp.write_text(json.dumps(rows));end=time.monotonic()+2
 while True:
  try:os.replace(tmp,dest);return
  except PermissionError:
   if time.monotonic()>end:raise
   time.sleep(.025)
def launch(name,mode,code=None):
 config=out/(name+'.config.json');config.write_text(json.dumps({'service':url,'mode':mode,'code':code,'name':name,'peer':name*4,'durationMs':24000}))
 commands[name]=[];clients[name]=subprocess.Popen([str(exe),'--shared-deck-state-probe',str(config),str(out/(name+'.json'))],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(name+'-profile'))},creationflags=subprocess.CREATE_NO_WINDOW)
 wait(lambda:state(name)['phase']=='joined')
def load(name,deck,identity,duration=180):command(name,{'t':'load','deck':deck,'identity':identity,'duration':duration})
def transport(name,deck,pos,at=None):
 c={'t':'transport','deck':deck,'pos':pos,'rate':1.,'playing':True,'launch':True,'seamless':False,'ramp':False}
 if at is not None:c['at']=at
 command(name,c)
try:
 url=json.loads(service.stdout.readline())['url'];assert url.startswith('http://127.0.0.1:')
 launch('a','host');code=state('a')['room'];launch('b','join',code)
 wait(lambda:state('a')['compatiblePeers']==state('b')['compatiblePeers']==1 and state('b')['clockSynced'])
 for i in range(4):load('a',i,'abcd'[i]*64)
 wait(lambda:decks('a')==decks('b') and all(d['load'] for d in decks('b')))
 for i in range(4):transport('b',i,10+i*.125)
 wait(lambda:decks('a')==decks('b') and all(d['transport'] for d in decks('a')))
 evidence['fourDeckActions']=decks('a')
 at=state('a')['sessionNow']+150
 transport('a',0,30,at);transport('b',0,37.125,at)
 wait(lambda:decks('a')==decks('b') and decks('a')[0]['transport'] and decks('a')[0]['transport']['pos']==37.125)
 assert decks('a')[0]['transport']['peer']=='bbbb'
 old=decks('a')[0]['load'];load('a',0,'a'*64)
 wait(lambda:decks('a')==decks('b') and decks('a')[0]['load']!=old and decks('a')[0]['transport'] is None)
 transport('a',0,55.5);wait(lambda:decks('a')==decks('b') and decks('a')[0]['transport'] and decks('a')[0]['transport']['pos']==55.5)
 load('b',1,'',0);wait(lambda:decks('a')==decks('b') and decks('a')[1]['load']['identity']=='' and decks('a')[1]['transport'] is None)
 command('b',{'t':'reconnect'});wait(lambda:state('b')['phase']=='reconnecting');load('a',2,'e'*64)
 wait(lambda:state('b')['phase']=='joined' and state('b')['compatiblePeers']==1 and decks('a')==decks('b') and decks('b')[2]['load']['identity']=='e'*64)
 before=decks('b');command('a',{'t':'handoff','peer':'bbbb'});wait(lambda:state('a')['authority']==state('b')['authority']=='bbbb');assert decks('a')==decks('b')==before
 command('a',{'t':'disconnect'});wait(lambda:state('b')['peers']==0);launch('c','join',code)
 wait(lambda:state('c')['compatiblePeers']==1 and decks('c')==decks('b'));assert decks('c')==before
 command('b',{'t':'disconnect'});wait(lambda:state('c')['authority']=='cccc');assert decks('c')==before
 transport('c',3,71.5);wait(lambda:decks('c')[3]['transport'] and decks('c')[3]['transport']['peer']=='cccc')
 evidence['successor']=report('c');(out/'events.json').write_text(json.dumps(evidence,indent=2))
 for name,proc in clients.items():
  assert proc.wait(timeout=32)==0
  r=report(name);assert r['status']=='CAPTURED' and not r['errors'] and not r['audioDeviceOpened'] and not r['midiDeviceOpened'],r
 with urllib.request.urlopen(url+'/health',timeout=3) as response:assert json.load(response)['sessionProtocol']==21
 result={'status':'PASS','nativeProcesses':3,'checks':['four shared load identities and resolved transport targets','simultaneous timestamp/peer ordering','same-audio reload starts a new lineage','shared unload tombstone','reconnect and snapshot repair','handoff and joining after handoff','authority succession retains active timelines'], 'scope':'Actual native state path and existing service, same-PC loopback application relay; no audio/MIDI device or remote playback alignment','sharedPlaybackTested':False,'trackTransferTested':False,'WANTested':False}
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
