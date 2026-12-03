import {test,after} from 'node:test';
import assert from 'node:assert/strict';
import {NativePeer,loadNativePeer} from './native-peer.mjs';
const rtc=await loadNativePeer();rtc.initLogger('Error',()=>{});after(()=>rtc.cleanup());
const wait=async check=>{const end=Date.now()+10000;while(!check()){if(Date.now()>end)throw Error('Native peer timeout');await new Promise(r=>setTimeout(r,10));}};
test('rejecting one ICE candidate preserves the accepted description and other candidates',()=>{
  const id='0123456789abcdef0123456789abcdef';
  const accepted=[];
  const peer=Object.assign(Object.create(NativePeer.prototype),{
    id,initiator:false,closed:false,remote:false,remoteCandidates:0,rejectedCandidates:0,candidates:[],
    pc:{
      setRemoteDescription(){},
      addRemoteCandidate(candidate){
        if(candidate==='rejected')throw Error('Candidate rejected by native transport');
        accepted.push(candidate);
      }
    },
    close(reason){this.closed=true;this.closeReason=reason;}
  });
  const ice = candidate => peer.accept('ice',{id,candidate,mid:'0'});
  ice('rejected');
  ice('queued');
  peer.accept('offer',{id,sdp:'offer'});
  ice('rejected');
  ice('live');
  assert.equal(peer.closed,false);
  assert.equal(peer.remote,true);
  assert.equal(peer.rejectedCandidates,2);
  assert.equal(peer.remoteCandidates,2);
  assert.deepEqual(accepted,['queued','live']);
});

test('rejecting a remote description closes its direct attempt',()=>{
  const id='0123456789abcdef0123456789abcdef';
  const peer=Object.assign(Object.create(NativePeer.prototype),{
    id,initiator:true,closed:false,remote:false,candidates:[],
    pc:{setRemoteDescription(){throw Error('Invalid description');}},
    close(reason){this.closed=true;this.closeReason=reason;}
  });
  peer.accept('answer',{id,sdp:'invalid'});
  assert.equal(peer.closed,true);
  assert.equal(peer.closeReason,'remote-signal-rejected');
});

test('actual native UDP peers carry independent control/bulk channels and close cleanly',async()=>{
  const peers=[],received=[[],[]];const id='0123456789abcdef0123456789abcdef';
  try{
    for(let i=0;i<2;i++)peers.push(new NativePeer({rtc,id,initiator:i===0,signal:(type,data)=>peers[1-i]?.accept(type,data),receive:(lane,bytes)=>received[i].push({lane,bytes}),changed:()=>{}}));
    await wait(()=>peers.every(p=>p.isOpen()));
    assert.equal(peers[0].send(0,Buffer.from('control')),true);
    assert.equal(peers[0].send(1,Buffer.alloc(65556,7)),true);
    assert.equal(peers[1].send(0,Buffer.from('reply')),true);
    await wait(()=>received[1].length===2&&received[0].length===1);
    assert.deepEqual(received[1].find(p=>p.lane===1).bytes,Buffer.alloc(65556,7));
    assert.equal(received[1].find(p=>p.lane===0).bytes.toString(),'control');
    assert.equal(peers[0].report().path,'direct');assert.equal(peers[0].report().transport,'UDP');
    peers[0].close();await wait(()=>peers[1].closed);assert.equal(peers[0].timer?peers[0].timer._destroyed:true,true);
    assert.equal(peers[0].send(0,Buffer.from('closed')),false);assert.equal(peers[0].channels.size,0);assert.equal(peers[0].pc,null);
  }finally{peers.forEach(p=>p.close());}
});
