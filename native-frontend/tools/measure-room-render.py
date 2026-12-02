import json,math,pathlib,statistics,sys
if len(sys.argv)!=3 or sys.argv[1]!='--same-host':raise SystemExit('Use --same-host <test-directory>; different hosts cannot share this monotonic reference')
b=pathlib.Path(sys.argv[2]);events=json.loads((b/'events.json').read_text());rows=[];clocks=[]
for name in ('alignedSharedStart','zeroCueAlignedStart','pendingFollowViaUI'):
 for deck in (0,1):
  mapped=[]
  for peer,r in events[name]['reports'].items():
   if peer not in ('a','b'):continue
   d=r['decks'][deck];offset=statistics.median(x['localNs']-x['nativeNs']for x in r['nativeProtocol'][-12:]);mapped.append((d['rawHostNs']+offset,d['rawPosition'],d['rate']*(r['servo'][deck].get('renderedTrim')or 1)))
  assert len(mapped)==2;ref=max(v[0]for v in mapped);positions=[v[1]+(ref-v[0])*1e-9*v[2]for v in mapped];rows.append(dict(check=name,deck=deck,signedDifferenceMs=(positions[0]-positions[1])*1000))
for name,block in events.items():
 for peer,r in block.get('reports',block).items():
  if not isinstance(r,dict)or 'session'not in r:continue
  s=r['session'];rtt=s['rttMs']
  if s['authority']!=s['peer']and isinstance(rtt,(int,float))and math.isfinite(rtt):clocks.append(dict(check=name,peer=peer,rttMs=rtt,jitterMs=s['jitterMs'],lateControls=s['lateControls'],lateControlMaxMs=s['lateControlMaxMs']))
r=events['successorNewPeerControls']['c'];transfers=[{k:x.get(k)for k in ('elapsedMs','receivedBytes','size','analysisSize')}for x in r['transferEvents']if x['t']=='track-ready']
result=dict(scope='Six steady native render-position projections on one Windows host: map raw frame times using protocol localNs-nativeNs offsets and advance at actual rate/rendered trim to a common instant. No recording-start offsets, independent-host or physical-DAC claim.',crossPeerRenderPositions=rows,maximumAbsoluteProjectedRenderDifferenceMs=max(abs(x['signedDifferenceMs'])for x in rows),guestClockSamples=clocks,transfers=transfers)
(b/'public-measurements.json').write_text(json.dumps(result,indent=2));print(json.dumps(dict(renderMaxMs=result['maximumAbsoluteProjectedRenderDifferenceMs'],rttMinMs=min(x['rttMs']for x in clocks),rttMaxMs=max(x['rttMs']for x in clocks),jitterMaxMs=max(x['jitterMs']for x in clocks),transfers=transfers),indent=2))
