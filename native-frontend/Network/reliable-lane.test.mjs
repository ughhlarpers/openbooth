import {test} from 'node:test';
import assert from 'node:assert/strict';
import {ReliableLane,laneIdentity} from './reliable-lane.mjs';

const identity=laneIdentity('aaaa','a','bbbb','b');
function pair(){
  const received=[[],[]],wires=[[],[]];
  const lanes=received.map((out,i)=>new ReliableLane({identity,relay:p=>wires[i].push(Buffer.from(p)),deliver:(kind,p)=>out.push([kind,p.toString()]),retryMs:10000}));
  const flush=()=>{for(let n=0;n<20&&(wires[0].length||wires[1].length);n++)for(let i=0;i<2;i++)for(const p of wires[i].splice(0))lanes[1-i].receive(p);};
  return {received,wires,lanes,flush,close:()=>lanes.forEach(l=>l.close())};
}
test('identity binds both peer identities and process boots, regardless of direction',()=>{
  assert.deepEqual(identity,laneIdentity('bbbb','b','aaaa','a'));
  assert.notDeepEqual(identity,laneIdentity('aaaa','new','bbbb','b'));
});
test('lost direct packets replay in order; delayed duplicates cannot execute twice',()=>{
  const p=pair();try{
    const direct=[];p.lanes[0].direct=b=>{direct.push(Buffer.from(b));return true;};
    for(const s of ['one','two','three'])p.lanes[0].send(1,Buffer.from(s));
    p.lanes[1].receive(direct[2]);assert.equal(p.received[1].length,0);
    p.lanes[0].replay();p.flush();assert.deepEqual(p.received[1],[[1,'one'],[1,'two'],[1,'three']]);
    for(const packet of direct)p.lanes[1].receive(packet);p.flush();assert.equal(p.received[1].length,3);
    assert.equal(p.lanes[0].pendingBytes,0);assert.equal(p.lanes[0].timer,null);assert.equal(p.lanes[1].heldBytes,0);
  }finally{p.close();}
});
test('lost acknowledgment is repaired by a duplicate without redelivery',()=>{
  const p=pair();try{p.lanes[0].send(2,Buffer.from('audio'));p.lanes[1].receive(p.wires[0].shift());p.wires[1]=[];p.lanes[0].replay();p.flush();assert.equal(p.received[1].length,1);assert.equal(p.lanes[0].pending.size,0);}finally{p.close();}
});
test('malformed, future, wrong-generation and oversized packets cannot acknowledge or allocate',()=>{
  const p=pair();try{
    p.lanes[0].send(1,Buffer.from('control'));const frame=p.wires[0][0];
    const old=Buffer.from(frame);old[5]^=1;p.lanes[1].receive(old);
    const future=Buffer.from(frame);future.writeBigUInt64BE(257n,21);p.lanes[1].receive(future);
    p.lanes[0].receive(p.lanes[0].frame(2,99));assert.equal(p.lanes[0].pending.size,1);
    assert.equal(p.lanes[1].heldBytes,0);assert.equal(p.received[1].length,0);
    assert.throws(()=>p.lanes[0].send(1,Buffer.alloc(4*1024*1024)),/Invalid/);
    assert.equal(p.lanes[1].receive(Buffer.from('other')),false);
  }finally{p.close();}
});
test('send/receive queues are bounded and close clears packets and timers',()=>{
  const p=pair();try{
    for(let i=0;i<256;i++)p.lanes[0].send(2,Buffer.from('x'));
    assert.throws(()=>p.lanes[0].send(1,Buffer.from('overflow')),/queue is full/);
    p.close();assert.equal(p.lanes[0].pendingBytes,0);assert.equal(p.lanes[0].timer,null);assert.throws(()=>p.lanes[0].send(1,Buffer.from('x')),/closed/);
  }finally{p.close();}
});
