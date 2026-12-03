"""Four real native Windows booths; isolated service/profiles, silent mains.

Measures common-time native feedback, never recording start offsets or DACs.
"""
import argparse,array,hashlib,json,math,os,pathlib,struct,subprocess,time,wave
import four_dj_failure_diagnostics as route_diagnostics

p=argparse.ArgumentParser();p.add_argument('--exe',required=True,type=pathlib.Path);p.add_argument('--out',required=True,type=pathlib.Path)
p.add_argument('--source-software',action='store_true',help='Use the compiled-in engine with no physical audio device')
p.add_argument('--relay',action='store_true',help='Disable native direct peers in the local software-audio room')
p.add_argument('--verify-private-cue',action='store_true',help='Measure the private software bus and verify it stays out of programme recordings')
a=p.parse_args();exe=a.exe.resolve(strict=True);out=a.out.resolve()
if (a.relay or a.verify_private_cue) and not a.source_software:
 p.error('--relay and --verify-private-cue require --source-software')
if a.source_software and exe.with_name('syzygy-engine-x64.exe').exists():p.error('Use an isolated source-only runtime')
out.mkdir(parents=True,exist_ok=False);root=pathlib.Path(__file__).resolve().parents[2]
expected_path='relay' if a.relay else 'direct'
clients={};commands={};evidence={};alignments={};programme_windows={};service=None
failure_diagnostics = None
transfer_bulk = {}
reconnect_carrier = {}
join_carrier = {}
carrier_fallback = {}
continuity_windows = {}
continuity = {}
recording_frames = {}
sources=[]
for i in range(4):
 source=out/('track-'+str(i)+'.wav');cycle=b''.join(struct.pack('<hh',int(9000*math.sin(2*math.pi*(220+i*110)*j/24000)),int(7000*math.sin(2*math.pi*(330+i*110)*j/24000))) for j in range(24000))
 with wave.open(str(source),'wb') as f:f.setnchannels(2);f.setsampwidth(2);f.setframerate(24000);f.writeframes(cycle*60)
 sources.append(source)
digests=[hashlib.sha256(s.read_bytes()).hexdigest() for s in sources]
prepared=dict(prepared=True,bpm=120.,firstBeatSec=0.,key='8A',variable=False,beats=[],threeBand='Hjxa'*1000,rgb='',hotCues=[dict(hotCue=1,timeSec=2.,comment='Prepared cue')])

def report(n):
 end=time.monotonic()+2
 while True:
  try:return json.loads((out/(n+'.json')).read_text(encoding='utf-8'))
  except (OSError,ValueError):
   if time.monotonic()>end:raise
   time.sleep(.005)
def state(n):return report(n)['session']
def deck(n,i=0):return report(n)['decks'][i]
def wait(test,label,seconds=15):
 end=time.monotonic()+seconds
 while time.monotonic()<end:
  try:
   value=test()
   if value:return value
  except (OSError,ValueError,KeyError,TypeError,IndexError,StopIteration):pass
  time.sleep(.025)
 raise AssertionError('Timed out: '+label)
def command(n,data,ack=True):
 commands[n].append(dict(id=len(commands[n])+1,command=data));target=out/(n+'.commands.json');temporary=target.with_suffix('.tmp');temporary.write_text(json.dumps(commands[n]))
 end=time.monotonic()+2
 while True:
  try:os.replace(temporary,target);break
  except PermissionError:
   if time.monotonic()>end:raise
   time.sleep(.01)
 if ack:wait(lambda:report(n)['commandId']>=len(commands[n]),n+' input acknowledgement')
def read_now(n):
 try:return json.loads((out/(n+'.json')).read_text(encoding='utf-8'))
 except (OSError,ValueError):return None

def request_carrier_sample(n):
 commands[n].append(dict(id=len(commands[n])+1,command=dict(t='transport-evidence')))
 target=out/(n+'.commands.json');temporary=target.with_suffix('.tmp');end=time.monotonic()+.5
 while True:
  try:temporary.write_text(json.dumps(commands[n]));os.replace(temporary,target);return len(commands[n])
  except PermissionError:
   if time.monotonic()>end:raise
   time.sleep(.01)

def sample_carrier_after_timeout(names,seconds=3.0):
 deadline=time.monotonic()+seconds
 pending={};results={}
 for n in names:
  report_now=read_now(n);before_evidence=(report_now or {}).get('transportEvidence')
  before=bool(before_evidence)
  before_bulk=before_evidence.get('bulk') if isinstance(before_evidence,dict) else None
  pending[n]={'before':before,'beforeBulk':before_bulk,'requestId':None}
  try:pending[n]['requestId']=request_carrier_sample(n)
  except Exception as error:pending[n]['error']=repr(error)
 while pending and time.monotonic()<deadline:
  for n in list(pending):
   info=pending[n]
   if 'error' in info:
    results[n]=route_diagnostics.unavailable('missing','request failed: '+info['error']);del pending[n];continue
   report_now=read_now(n)
   if report_now is None:continue
   if report_now.get('commandId',0)<info['requestId']:continue
   evidence=report_now.get('transportEvidence')
   if evidence:
    results[n]=route_diagnostics.classify_sample(info['before'],True,evidence,expected_path,info['beforeBulk']);del pending[n]
  if pending:time.sleep(.05)
 for n,info in pending.items():
  report_now=read_now(n)
  if report_now is None:
   results[n]=route_diagnostics.unavailable('missing-report','report unreadable during bounded sample')
  else:
   processed=report_now.get('commandId',0)>=info['requestId']
   results[n]=route_diagnostics.classify_sample(info['before'],processed,report_now.get('transportEvidence'),expected_path,info['beforeBulk'])
 return results

def collect_failure_diagnostics(names,label,reason):
 reports={n:read_now(n) for n in names}
 result=route_diagnostics.build(reports,sample_carrier_after_timeout(names),expected_path,label,reason)
 injected=[value.strip() for value in os.environ.get('SYZYGY_TEST_WITHHOLD_DIRECT','').split(',') if value.strip()]
 if injected:
  result['injectedFault']={'kind':'withheld-direct-setup','pair':injected,
                           'source':'isolated room-test-service proxy'}
 return result

def gated_wait(names,label,test,seconds=15):
 global failure_diagnostics
 try:return wait(test,label,seconds)
 except AssertionError as failure:
  try:failure_diagnostics=collect_failure_diagnostics(names,label,str(failure))
  except Exception as diagnostic_error:
   failure_diagnostics={'label':label,'reason':str(failure),'diagnosticsError':repr(diagnostic_error)}
  raise
def launch(n,mode,code=None):
 config=out/(n+'.config.json');config.write_text(json.dumps(dict(service=url,mode=mode,code=code,peer=n*4,name='Test '+n,durationMs=100000,sharedTracks=True,iceServers=[],sourceSoftware=a.source_software,sourceDirect=not a.relay)));commands[n]=[]
 clients[n]=subprocess.Popen([str(exe),'--shared-mixer-probe',str(config),str(out/(n+'.json'))],env={**os.environ,'SYZYGY_NATIVE_PREVIEW_HOME':str(out/(n+'-profile'))},creationflags=subprocess.CREATE_NO_WINDOW)
 wait(lambda:report(n)['audioReady'] and report(n)['recording'] and state(n)['phase']=='joined',n+' launch')
def capture(label,names):evidence[label]={n:report(n) for n in names};print('PASS',label,flush=True)
def values(n):return {v['path']:v['value'] for v in state(n)['controls']}
def same_control(path,value,names):return all(abs(values(n).get(path,-1)-value)<1e-8 for n in names)
def alignment(label,names):
 rows=[];end=time.monotonic()+1.2
 while time.monotonic()<end:
  reports={n:report(n) for n in names};differences=[];points=[]
  for i in range(4):
   observed={}
   for n,r in reports.items():
    d=r['decks'][i];assert d['nativePlaying'] and d['rawHostNs']>0
    at=r['session']['sessionNow']+(d['rawHostNs']-r['nativeNowNs'])/1e6
    observed[n]=dict(at=at,position=d['rawPosition'],rate=d['rate'],rawHostNs=d['rawHostNs'])
   common=max(v['at'] for v in observed.values());positions=[v['position']+(common-v['at'])*v['rate']/1000 for v in observed.values()]
   differences.append((max(positions)-min(positions))*1000);points.append(observed)
  rows.append(dict(differenceMs=differences,points=points));time.sleep(.1)
 alignments[label]=rows
 maximum=max(max(r['differenceMs']) for r in rows)
 assert maximum<25,(label,maximum)
 for i in range(4):
  for n in names:assert len({r['points'][i][n]['rawHostNs'] for r in rows})>=3,'Not enough distinct render feedback'
 print('PASS',label,'maximum native-feedback difference ms',maximum,flush=True)
def programme(label,names):
 if a.source_software:
  starts={n:report(n)['recordingReport']['acceptedFrames'] for n in names}
  assert all(report(n)['recording'] and all(d['nativePlaying'] for d in report(n)['decks']) for n in names)
  wait(lambda:all(report(n)['recordingReport']['acceptedFrames']>=starts[n]+19200 for n in names),'programme frames '+label)
  programme_windows[label]={n:(starts[n],starts[n]+19200) for n in names}
  capture(label,names)
  return
 for n in names:command(n,dict(t='begin-capture'))
 time.sleep(.4)
 for n in names:command(n,dict(t='finish-capture'))
 for n in names:assert report(n)['capturedAudio']['finite'] and report(n)['capturedAudio']['rms']>.005
 capture(label,names)


def programme_heads(names):
    heads = {}
    for name in names:
        snapshot = report(name)
        assert snapshot["recording"] and all(deck["nativePlaying"] for deck in snapshot["decks"]), name
        heads[name] = snapshot["recordingReport"]["acceptedFrames"]
    return heads


def transition_window(label, starts):
    if not starts:
        return
    ends = programme_heads(starts)
    continuity_windows[label] = {name: (start, ends[name]) for name, start in starts.items()}


CONTINUITY_RMS_FLOOR = .05
CONTINUITY_PEAK_FLOOR = .005


def continuity_evidence(samples, begin, end, rate):
    block = rate // 100
    assert 0 <= begin < end <= len(samples) // 2 and end - begin >= 5 * block
    rows = []
    for at in range(begin, end, block):
        stop = min(at + block, end)
        channels = []
        for channel in range(2):
            segment = samples[2*at+channel:2*stop:2]
            channels.append((max(map(abs, segment)),
                             math.sqrt(math.fsum(value * value for value in segment) / len(segment))))
        rows.append(channels)
    minimum_rms = [min(row[channel][1] for row in rows) for channel in range(2)]
    minimum_peak = min(min(row[0][0], row[1][0]) for row in rows)
    assert min(minimum_rms) > CONTINUITY_RMS_FLOOR, (
        f"Low-energy 10 ms programme block (minimum channel RMS {min(minimum_rms)})")
    assert minimum_peak > CONTINUITY_PEAK_FLOOR, (
        f"Quiet 10 ms programme block (minimum stereo peak {minimum_peak})")
    return {"startFrame": begin, "endFrame": end, "frames": end - begin,
            "blocks": len(rows), "trailingPartialFrames": (end - begin) % block,
            "minimumStereoBlockPeak": minimum_peak,
            "minimumChannelRms": min(minimum_rms),
            "minimumChannelRmsByChannel": minimum_rms}


def continuity_negative_controls(rate=48000):
    block = rate // 100

    def voiced(frames, amplitude=.2):
        samples = array.array("f", [0.0]) * (2 * frames)
        for frame in range(frames):
            value = amplitude * math.sin(math.tau * 220 * frame / rate)
            samples[2*frame] = value
            samples[2*frame+1] = value
        return samples

    def old_peak_check(samples, frames):
        return min(min(max(map(abs, samples[2*at+channel:2*(at+block):2]))
                       for channel in range(2))
                   for at in range(0, frames - block + 1, block))

    # One full-scale sample in an otherwise silent block used to satisfy the
    # peak check. Its 10 ms RMS is sqrt(1/480) = .0456, below the energy floor.
    spike_frames = 6 * block
    spike = voiced(5 * block)
    spike.extend(array.array("f", [0.0]) * (2 * block))
    spike_at = 5 * block + 200
    spike[2*spike_at] = 1.0
    spike[2*spike_at+1] = 1.0
    old_spike_peak = old_peak_check(spike, spike_frames)
    assert old_spike_peak > CONTINUITY_PEAK_FLOOR, old_spike_peak
    try:
        continuity_evidence(spike, 0, spike_frames, rate)
    except AssertionError as failure:
        assert "RMS" in str(failure), failure
    else:
        raise AssertionError("Energy check accepted a mostly silent block with one loud sample")

    # A trailing partial block must not be skipped, even though the old
    # full-block peak loop stopped before it.
    partial = block // 2
    trailing_frames = 5 * block + partial
    trailing = voiced(5 * block)
    trailing.extend(array.array("f", [0.0]) * (2 * partial))
    old_trailing_peak = old_peak_check(trailing, trailing_frames)
    assert old_trailing_peak > CONTINUITY_PEAK_FLOOR, old_trailing_peak
    try:
        continuity_evidence(trailing, 0, trailing_frames, rate)
    except AssertionError as failure:
        assert "RMS" in str(failure), failure
    else:
        raise AssertionError("Energy check skipped the trailing partial block")

    return {"oneSampleBlock": {"oldMinimumPeak": old_spike_peak,
                               "newMinimumRms": math.sqrt(1 / block), "rejected": True},
            "trailingPartial": {"partialFrames": partial, "oldPeakIgnored": True, "rejected": True}}


def verify_private_cue(names):
 for n in names:command(n,dict(t='monitor',field='mix',value=0),ack=False)
 command('a',dict(t='ui-control',path='ch0.fader',value=0))
 wait(lambda:same_control('ch0.fader',0,names),'muted programme channel with private CUE')
 time.sleep(.22)
 for n in names:command(n,dict(t='capture-phones-peak'))
 peaks={n:report(n)['capturedAudio']['phonesPeak'] for n in names}
 assert peaks['a']>.01 and all(peaks[n]<1e-6 for n in names if n!='a'),peaks
 programme('mutedDeckPrivateCue',names)
 command('a',dict(t='monitor',field='cue',deck=0,on=False))
 time.sleep(.12)
 command('a',dict(t='capture-phones-peak'))
 off=report('a')['capturedAudio']['phonesPeak']
 assert off<1e-6,off
 command('a',dict(t='ui-control',path='ch0.fader',value=.5))
 wait(lambda:same_control('ch0.fader',.5,names),'restore shared fader')
 return dict(active=peaks,afterCueOff=off)


def tone_amplitude(stereo,channel,frequency):
 signal=stereo[channel::2]
 step=math.tau*frequency/48000
 real=math.fsum(v*math.cos(i*step) for i,v in enumerate(signal))
 imaginary=math.fsum(v*math.sin(i*step) for i,v in enumerate(signal))
 return 2*math.hypot(real,imaginary)/len(signal)


def transport_bulk(names,label):
 for name in names:command(name,dict(t='transport-evidence'))
 rows={}
 for name in names:
  transport=wait(lambda name=name:report(name)['transportEvidence'],label+' '+name)
  rows[name]=transport['bulk']
 return rows


def carrier_delta(before,after,label):
 rows={}
 for name,bulk in after.items():
  rows[name]=route_diagnostics.counter_delta(before.get(name),bulk,expected_path)
 return rows


try:
 negative_control=continuity_negative_controls()
 service=subprocess.Popen([str(exe.parent/'node.exe'),str(root/'native-frontend/tools/room-test-service.mjs'),'--four-dj'],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=(out/'service.log').open('w'),creationflags=subprocess.CREATE_NO_WINDOW)
 url=json.loads(service.stdout.readline())['url'];launch('a','host');code=state('a')['room']
 for n in 'bcd':launch(n,'join',code)
 names=list('abcd');gated_wait(names,'four native '+expected_path+' peers',lambda:all(state(n)['compatiblePeers']==3 and state(n)['clockSettled'] and state(n)['transportPath']==expected_path for n in names))
 capture('fourNativeMembers',names)
 for i,n in enumerate(names):command(n,dict(t='load',deck=i,source=str(sources[i]),preparation={**prepared,'title':'Four-DJ track '+str(i)}),ack=False)
 wait(lambda:all(all(d['ready'] for d in report(n)['decks']) for n in names),'sixteen ready native deck instances',30)
 for n in names:
  for i in range(4):
   d=deck(n,i);assert d['identity']==digests[i] and d['prepared'] and not d['analysisWorker']
   if n!=names[i]:assert d['sharedAnalysis']
   assert all(deck(other,i)['analysisHash']==d['analysisHash'] for other in names)
 if a.source_software:
  for name in names: command(name,dict(t='transport-evidence'),ack=False)
  required = expected_path + 'Bytes'
  other = 'directBytes' if a.relay else 'relayBytes'
  for index,name in enumerate(names):
   transport = wait(lambda: report(name)['transportEvidence'], name+' bulk counters')
   transfer_bulk[name] = transport['bulk']
   expected_payload = sources[index].stat().st_size * (len(names) - 1)
   assert transfer_bulk[name][required] >= expected_payload, (name, expected_payload, transfer_bulk)
   assert transfer_bulk[name][other] == 0, (name, transfer_bulk)
 capture('concurrentFourSourceTransfers',names)
 for i,n in enumerate(names):command(n,dict(t='ui-control',path=f'ch{i}.fader',value=.5+i*.05),ack=False)
 wait(lambda:all(same_control(f'ch{i}.fader',.5+i*.05,names) for i in range(4)),'four authors mixer')
 at=state('a')['sessionNow']+100
 for i,n in enumerate(names):command(n,dict(t='control',path='ch0.eqHi',value=.3+i*.1,at=at),ack=False)
 wait(lambda:same_control('ch0.eqHi',.6,names),'four-author mixer tie')
 at=state('a')['sessionNow']+100
 for i,n in enumerate(names):command(n,dict(t='cue-edit',deck=0,slot=0,cue=dict(timeSec=3.+i,comment='Edited '+n,color=dict(r=20+i*50,g=80,b=180)),at=at),ack=False)
 wait(lambda:all(deck(n)['cueBank'][0]['timeSec']==6. and deck(n)['cueBank'][0]['comment']=='Edited d' for n in names),'four-author hot cue tie')
 command('c',dict(t='grid-input',deck=2,action='later'));wait(lambda:all(abs(deck(n,2)['gridOrigin']-.001)<1e-6 for n in names),'shared live grid')
 command('d',dict(t='master-tempo',deck=3,on=False));wait(lambda:all(not deck(n,3)['masterTempo'] for n in names),'shared master tempo')
 command('b',dict(t='color-param',value=.4));wait(lambda:all(abs(report(n)['colorControls']['scfx.param']-.4)<.001 for n in names),'shared color parameter')
 private_fields=('master','phonesLevel','phonesMix','privateCue')
 before={n:{k:report(n)[k] for k in private_fields} for n in 'bcd'}
 local_master=0 if a.source_software else .65
 if not a.source_software:command('a',dict(t='monitor',field='master',value=local_master))
 command('a',dict(t='monitor',field='phones',value=.25))
 command('a',dict(t='monitor',field='cue',deck=0,on=True))
 wait(lambda:report('a')['master']==local_master and report('a')['phonesLevel']==.25 and report('a')['privateCue'][0],'local monitoring settings')
 assert all({k:report(n)[k] for k in private_fields}==before[n] for n in 'bcd')
 capture('sharedEditsPrivateMonitoringValues',names)
 for i,n in enumerate(names):command(n,dict(t='quantize',deck=i,on=False));command(n,dict(t='play',deck=i))
 wait(lambda:all(all(d['nativePlaying'] for d in report(n)['decks']) for n in names),'four playing decks');command('d',dict(t='hot',deck=0,slot=0));wait(lambda:all(deck(n)['rawPosition']>=6. for n in names),'fourth DJ shared hot-cue trigger');time.sleep(.8);alignment('steadyFourClients',names);programme('fourIndependentProgrammeCaptures',names)
 cue_bus=verify_private_cue(names) if a.verify_private_cue else None
 before_reconnect = programme_heads(names) if a.source_software else {}
 command('d',dict(t='reconnect'));wait(lambda:state('d')['phase']=='reconnecting','reconnect starts');gated_wait(names,'four-peer recovery',lambda:all(state(n)['compatiblePeers']==3 and state(n)['clockSettled'] and state(n)['transportPath']==expected_path for n in names));time.sleep(.8);alignment('reconnectedFourClients',names)
 transition_window('reconnect',before_reconnect)
 capture('reconnectRetainsState',names)
 if a.source_software:
  after_reconnect=transport_bulk(names,'post-reconnect bulk counters')
  reconnect_carrier=carrier_delta(transfer_bulk,after_reconnect,'reconnect')
 survivors=list('bcd')
 before_departure = programme_heads(survivors) if a.source_software else {}
 command('a',dict(t='disconnect'));wait(lambda:all(state(n)['authority']=='bbbb' and state(n)['compatiblePeers']==2 for n in survivors),'host succession')
 launch('e','join',code);names=list('bcde');gated_wait(names,'replacement fourth DJ cached source recovery',lambda:all(all(d['ready'] and d['nativePlaying'] for d in report(n)['decks']) and state(n)['compatiblePeers']==3 and state(n)['clockSettled'] and state(n)['transportPath']==expected_path for n in names),30)
 assert all(deck('e',i)['sharedAnalysis'] and deck('e',i)['identity']==digests[i] for i in range(4));assert deck('e')['cueBank'][0]['comment']=='Edited d' and report('e')['privateCue']==[False]*4
 if a.source_software:
  after_join=transport_bulk(names,'post-join bulk counters')
  join_carrier=carrier_delta({**transfer_bulk,**after_reconnect},after_join,'replacement join')
  for label,rows in (('reconnect',reconnect_carrier),('replacementJoin',join_carrier)):
   fallback={name:row for name,row in rows.items() if row['fallback']}
   if fallback:print('WARN carrier fallback',label,fallback,flush=True)
   carrier_fallback[label]=fallback
 command('e',dict(t='ui-control',path='ch3.eqLo',value=.44));wait(lambda:same_control('ch3.eqLo',.44,names),'new fourth DJ edits mixer');time.sleep(.8);alignment('successorFourClients',names);programme('successorProgrammeCaptures',names)
 transition_window('hostSuccession',before_departure)
 capture('hostGoneReplacementFourthDj',names)
 for n in clients:
  r=report(n)
  assert not r['errors'] and r['mainsPeak']==0
  if a.source_software:assert r['sourceSoftware'] is True and r['audioDeviceOpened'] is False and r['engineSimulation'] is False
 window_rms={label:{} for label in programme_windows}
 cue_tones={}
 if a.verify_private_cue:
  for n in clients:command(n,dict(t='finish-probe'),ack=False)
 for n,proc in clients.items():
  assert proc.wait(timeout=110)==0
  r=report(n);assert r['status']=='CAPTURED' and r['recordingReport']['status']=='PASS' and r['recordingReport']['droppedFrames']==0
  data=(out/(n+'.wav')).read_bytes();at=12;chunks={}
  while at+8<=len(data):key,size=struct.unpack_from('<4sI',data,at);chunks[key]=data[at+8:at+8+size];at+=8+size+(size&1)
  samples=array.array('f');samples.frombytes(chunks[b'data']);assert len(samples)>48000 and all(math.isfinite(v) for v in samples) and max(abs(v) for v in samples)>.01
  assert r['recordingReport']['acceptedFrames']==r['recordingReport']['writtenFrames']==len(samples)//2
  recording_frames[n] = len(samples)//2
  if a.source_software:
   assert data[:4]==b'RIFF' and data[8:12]==b'WAVE'
   tag, channels, rate, _, frame_size, bits = struct.unpack_from('<HHIIHH', chunks[b'fmt '])
   assert (tag, channels, rate, frame_size, bits)==(3, 2, 48000, 8, 32)
   assert len(samples)%2==0
   for label, windows in continuity_windows.items():
    if n not in windows:
     continue
    try:
     continuity.setdefault(label, {})[n] = continuity_evidence(samples, *windows[n], rate)
    except AssertionError as failure:
     raise AssertionError(f'{label}/{n}: {failure}') from failure
  for label,windows in programme_windows.items():
   if n not in windows:continue
   begin,end=windows[n]
   assert 0<=begin<end<=len(samples)//2
   stereo=samples[2*begin:2*end]
   rms=[math.sqrt(math.fsum(v*v for v in stereo[channel::2])/(end-begin)) for channel in range(2)]
   assert min(rms)>.005,(label,n,rms)
   window_rms[label][n]=rms
   if a.verify_private_cue and label in ('fourIndependentProgrammeCaptures','mutedDeckPrivateCue'):
    cue_tones.setdefault(n,{})[label]=dict(
        deckA=[tone_amplitude(stereo,0,220),tone_amplitude(stereo,1,330)],
        deckB=[tone_amplitude(stereo,0,330),tone_amplitude(stereo,1,440)])
 if a.verify_private_cue:
  for n,tones in cue_tones.items():
   opened,muted=tones['fourIndependentProgrammeCaptures'],tones['mutedDeckPrivateCue']
   assert min(opened['deckA'])>.01 and min(muted['deckB'])>.01,(n,tones)
   assert all(after<before*.01 for before,after in zip(opened['deckA'],muted['deckA'])),(n,tones)
 assert [hashlib.sha256(s.read_bytes()).hexdigest() for s in sources]==digests
 (out/'result.json').write_text(json.dumps(dict(status='PASS',checks=list(evidence),alignmentMaxMs={k:max(max(r['differenceMs']) for r in rows) for k,rows in alignments.items()},recordings=len(clients), recordingFrames=recording_frames, transferBulkBytes=transfer_bulk, transferAfterReconnect=reconnect_carrier, transferAfterJoin=join_carrier, carrierFallback=carrier_fallback, continuityNegativeControl=negative_control, programmeContinuity=continuity, programmeWindowRms=window_rms,privateCueBus=cue_bus,privateCueProgrammeTones=cue_tones,transport=expected_path,sourceSoftware=a.source_software,scope='Four simultaneous native Windows booths on one PC; four-deck transfer/playback, common-time native feedback, independent recordings, host succession and replacement. Software audio without physical devices.' if a.source_software else 'Four simultaneous native Windows booths on one PC; native test output with muted mains. No listening or hardware acceptance.'),indent=2));print('ALL PASS',flush=True)
except Exception as error:
 failure=dict(status='FAIL',error=str(error),checks=list(evidence))
 if failure_diagnostics is not None:failure['failureDiagnostics']=failure_diagnostics
 (out/'result.json').write_text(json.dumps(failure,indent=2));raise
finally:
 (out/'events.json').write_text(json.dumps(evidence,indent=2));(out/'alignment.json').write_text(json.dumps(alignments,indent=2))
 for proc in clients.values():
  if proc.poll() is None:proc.kill();proc.wait(timeout=5)
 if service is not None and service.poll() is None:service.stdin.close();service.wait(timeout=8)
