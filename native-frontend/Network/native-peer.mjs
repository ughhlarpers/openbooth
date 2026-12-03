// The optional native library lives only in the supervised room helper. Offline
// Solo never imports it. Failure to load it leaves the application relay usable.
export const loadNativePeer=()=>import('./vendor/rtc/node_modules/node-datachannel/dist/esm/lib/index.mjs');
const CHANNELS=['syzygy-control-1','syzygy-bulk-1'];
const validId=id=>typeof id==='string'&&/^[a-f0-9]{32}$/.test(id);
const libraries=new WeakMap();

export function validNativeSignal(type,data,id){
  if(!data||data.id!==id)return false;
  if(type==='ice')return typeof data.candidate==='string'&&data.candidate.length<=4096
    &&typeof data.mid==='string'&&data.mid.length<=64;
  return (type==='offer'||type==='answer')&&typeof data.sdp==='string'&&data.sdp.length<=65536;
}

export class NativePeer {
  constructor({rtc,id,initiator,signal,receive,changed,iceServers=[]}){
    if(!validId(id))throw Error('Invalid direct connection identity');
    Object.assign(this,{id,initiator,signal,receive,changed});this.channels=new Map();this.candidates=[];this.remote=false;this.closed=false;
    this.localDescription=false;this.localCandidates=0;this.remoteCandidates=0;this.rejectedCandidates=0;this.closeReason='';
    rtc.initLogger('Error',()=>{});
    try{this.pc=new rtc.PeerConnection('syzygy-'+id,{iceServers,maxMessageSize:4*1024*1024});}
    catch(e){if(!(libraries.get(rtc)>0))rtc.cleanup();throw e;}
    this.rtc=rtc;libraries.set(rtc,(libraries.get(rtc)??0)+1);
    this.pc.onLocalDescription((sdp,type)=>{if(!this.closed){this.localDescription=true;this.signal(type,{id,sdp});}});
    this.pc.onLocalCandidate((candidate,mid)=>{if(!this.closed){++this.localCandidates;this.signal('ice',{id,candidate,mid});}});
    this.pc.onStateChange(state=>{if(this.closed)return;if(['failed','closed','disconnected'].includes(state))this.close('peer-'+state);});
    this.pc.onDataChannel(channel=>this.bind(channel));
    this.timer=setTimeout(()=>{if(!this.isOpen())this.close('setup-timeout');},10000);
    if(initiator)for(const name of CHANNELS)this.bind(this.pc.createDataChannel(name));
  }
  bind(channel){
    if(this.closed){try{channel.close();}catch{}return;}
    const index=CHANNELS.indexOf(channel.getLabel());
    if(index<0||this.channels.has(index)){channel.close();return;}
    this.channels.set(index,channel);
    channel.onOpen(()=>{if(this.closed)return;if(this.isOpen())clearTimeout(this.timer);this.changed();});
    channel.onClosed(()=>this.close('channel-closed'));channel.onError(()=>this.close('channel-error'));
    channel.onMessage(packet=>{if(!this.closed&&Buffer.isBuffer(packet)&&packet.length<=4*1024*1024)this.receive(index,packet);});
  }
  addRemoteCandidate({candidate,mid}){
    try{this.pc.addRemoteCandidate(candidate,mid);++this.remoteCandidates;}
    catch{++this.rejectedCandidates;}
  }
  accept(type,data){
    if(this.closed||!validNativeSignal(type,data,this.id))return;
    if(type==='ice'){
      // An unusable route must not discard candidates already accepted by ICE.
      if(this.remote)this.addRemoteCandidate(data);
      else if(this.candidates.length<64)this.candidates.push(data);
      return;
    }
    try{
      if((type==='offer'&&!this.initiator||type==='answer'&&this.initiator)&&!this.remote){
        this.pc.setRemoteDescription(data.sdp,type);this.remote=true;
        for(const candidate of this.candidates)this.addRemoteCandidate(candidate);
        this.candidates=[];
      }
    }catch{this.close('remote-signal-rejected');}
  }
  isOpen(){return !this.closed&&CHANNELS.every((_,i)=>this.channels.get(i)?.isOpen());}
  send(index,packet){
    const channel=this.channels.get(index);
    if(this.closed||!channel?.isOpen()||packet.length>channel.maxMessageSize()||channel.bufferedAmount()+packet.length>4*1024*1024)return false;
    if(channel.sendMessageBinary(packet))return true;
    // A connected libdatachannel transport returns false for queued sends.
    // The queue can drain before JS observes it. Keep the packet pending;
    // a concurrent disconnect still replays it through the relay.
    return channel.isOpen()&&this.pc?.state()==='connected';
  }
  report(){
    if(!this.isOpen())return {path:'relay'};
    try{const pair=this.pc.getSelectedCandidatePair();return {path:'direct',rttMs:this.pc.rtt(),localType:pair?.local?.type??'',remoteType:pair?.remote?.type??'',transport:pair?.local?.transportType??''};}catch{return {path:'direct'};}
  }
  setupEvidence(){
    return {role:this.initiator?'offerer':'answerer',localDescription:this.localDescription,remoteDescription:this.remote,
      localCandidates:this.localCandidates,remoteCandidates:this.remoteCandidates,rejectedCandidates:this.rejectedCandidates,
      openChannels:[...this.channels.values()].filter(c=>c.isOpen()).length,
      closeReason:this.closeReason};
  }
  close(reason='local-close'){
    if(this.closed)return;this.closed=true;this.closeReason=reason;clearTimeout(this.timer);this.candidates=[];
    for(const c of this.channels.values())try{c.close();}catch{}this.channels.clear();
    // The binding retains its final state callback until its wrapper is freed.
    // Drop our wrapper reference so that callback cannot form a retained cycle.
    const pc=this.pc;this.pc=null;try{pc.close();}catch{}this.changed();
    const rtc=this.rtc;libraries.set(rtc,libraries.get(rtc)-1);
    setImmediate(()=>{if(libraries.get(rtc)===0){libraries.delete(rtc);rtc.cleanup();}});
  }
}
