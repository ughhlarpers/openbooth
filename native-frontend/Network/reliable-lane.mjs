import {createHash} from 'node:crypto';

const MAGIC=Buffer.from('SYD1'),HEADER=29,MAX_PACKET=4*1024*1024-64;
const MAX_BYTES=8*1024*1024,MAX_PENDING=256;
export function laneIdentity(a,bootA,b,bootB){
  return createHash('sha256').update(JSON.stringify([[a,bootA],[b,bootB]].sort(([x],[y])=>x<y?-1:x>y?1:0))).digest().subarray(0,16);
}

// One bounded, ordered stream above either carrier. Retain only unacknowledged
// packets, so a failed direct channel can replay through the existing relay.
// No musical timestamps or payloads are interpreted here.
export class ReliableLane {
  constructor({identity,relay,deliver,direct=()=>false,retryMs=500}){
    if(!Buffer.isBuffer(identity)||identity.length!==16)throw Error('Invalid lane identity');
    Object.assign(this,{identity,relay,deliver,direct,retryMs});
    this.next=1;this.received=0;this.pending=new Map();this.held=new Map();
    this.pendingBytes=0;this.heldBytes=0;this.closed=false;this.timer=null;
    this.directBytes=0;this.relayBytes=0;this.replays=0;
  }
  static recognizes(packet){return Buffer.isBuffer(packet)&&packet.length>=4&&packet.subarray(0,4).equals(MAGIC);}
  frame(type,seq,payload=Buffer.alloc(0)){
    const out=Buffer.allocUnsafe(HEADER+payload.length);MAGIC.copy(out);out[4]=type;this.identity.copy(out,5);out.writeBigUInt64BE(BigInt(seq),21);payload.copy(out,HEADER);return out;
  }
  transmit(packet,forceRelay=false){
    if(!forceRelay)try{if(this.direct(packet)){this.directBytes+=packet.length;return;}}catch{}
    this.relay(packet);this.relayBytes+=packet.length;
  }
  send(kind,payload){
    if(this.closed)throw Error('Peer lane is closed');
    if(![1,2].includes(kind)||!Buffer.isBuffer(payload)||payload.length>MAX_PACKET)throw Error('Invalid peer packet');
    if(!Number.isSafeInteger(this.next+1)||this.pending.size>=MAX_PENDING||this.pendingBytes+HEADER+1+payload.length>MAX_BYTES)throw Error('Peer send queue is full');
    const seq=this.next,packet=this.frame(1,seq,Buffer.concat([Buffer.from([kind]),payload]));
    // Insert before sending: an in-process test carrier may acknowledge inline.
    this.pending.set(seq,packet);this.pendingBytes+=packet.length;++this.next;
    try{this.transmit(packet);}catch(e){this.pending.delete(seq);this.pendingBytes-=packet.length;--this.next;throw e;}
    this.arm();
  }
  receive(packet){
    if(!ReliableLane.recognizes(packet))return false;
    if(this.closed||packet.length<HEADER||packet.length>MAX_PACKET+HEADER+1||!packet.subarray(5,21).equals(this.identity))return true;
    const sequence=packet.readBigUInt64BE(21);if(sequence>BigInt(Number.MAX_SAFE_INTEGER))return true;const seq=Number(sequence);
    if(packet[4]===2){
      if(packet.length!==HEADER||seq>=this.next)return true;
      for(const [n,p]of this.pending){if(n>seq)break;this.pending.delete(n);this.pendingBytes-=p.length;}
      this.arm();return true;
    }
    if(packet[4]!==1||packet.length<HEADER+1||![1,2].includes(packet[HEADER])||seq<1)return true;
    if(seq>this.received&&seq-this.received<=MAX_PENDING&&!this.held.has(seq)&&this.heldBytes+packet.length<=MAX_BYTES){
      this.held.set(seq,Buffer.from(packet));this.heldBytes+=packet.length;
      while(this.held.has(this.received+1)){
        const next=this.held.get(++this.received);this.held.delete(this.received);this.heldBytes-=next.length;
        this.deliver(next[HEADER],next.subarray(HEADER+1));
      }
    }
    try{this.transmit(this.frame(2,this.received));}catch{}return true;
  }
  replay(){
    if(this.closed)return;
    for(const packet of [...this.pending.values()])try{this.transmit(packet,true);++this.replays;}catch{break;}
  }
  arm(){
    if(!this.pending.size){clearTimeout(this.timer);this.timer=null;return;}
    if(!this.timer&&!this.closed)this.timer=setTimeout(()=>{this.timer=null;this.replay();this.arm();},this.retryMs);
  }
  close(){this.closed=true;clearTimeout(this.timer);this.timer=null;this.pending.clear();this.held.clear();this.pendingBytes=this.heldBytes=0;}
}
