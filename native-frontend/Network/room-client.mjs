import {TrackTransfers} from './track-transfers.mjs';
import {ReliableLane,laneIdentity} from './reliable-lane.mjs';
import {NativePeer,loadNativePeer,validNativeSignal} from './native-peer.mjs';
import {randomBytes} from 'node:crypto';
import {pathToFileURL} from 'node:url';
import WebSocket from './vendor/ws/wrapper.mjs';

export const SESSION_PROTOCOL=21;
const LIMIT=4*1024*1024;
const peerPattern=/^[a-z0-9]{4,16}$/;
export function serviceOrigin(input){
  const u=new URL(input);const local=['127.0.0.1','[::1]','localhost'].includes(u.hostname);
  if(u.username||u.password||u.search||u.hash||u.pathname!=='/'||(u.protocol!=='https:'&&!(u.protocol==='http:'&&local)))throw Error('Use an HTTPS service origin, or HTTP on loopback');
  return u.origin;
}
const object=v=>v&&typeof v==='object'&&!Array.isArray(v);
const bulkTotals=()=>({directBytes:0,relayBytes:0});

// Room transport only: authenticated sender identity and original payloads are
// preserved. Musical clocks, ordering, snapshots and the servo belong above it.
export class RoomClient {
  constructor(emit,{direct=true,rtcLoader=loadNativePeer,signalJoinTimeoutMs=6000,signalPingIntervalMs=5000,signalPongTimeoutMs=5000}={}){
    this.directEnabled=direct;this.rtcLoader=rtcLoader;this.directPeers=new Map();this.emit=emit;this.epoch=0;this.closed=true;this.peers=new Map();this.receivedBytes=0;this.sentBytes=0;this.retiredBulk=bulkTotals();this.rtcReady=false;this.directSetupError='';
    this.signalJoinTimeoutMs=signalJoinTimeoutMs;
    this.signalPingIntervalMs=signalPingIntervalMs;
    this.signalPongTimeoutMs=signalPongTimeoutMs;
  }
  state(phase){this.phase=phase;this.emit({t:'state',phase,room:this.room??'',peer:this.peer??'',host:this.host??'',role:this.host===this.peer?'host':'guest',peers:[...this.peers.keys()],names:Object.fromEntries([...this.peers].map(([id,p])=>[id,p.name])),boots:Object.fromEntries([...this.peers].map(([id,p])=>[id,p.boot])),path:this.directPath(),directSetup:phase==='joined'?this.directSetupEvidence():null,links:Object.fromEntries([...this.directPeers].map(([id,r])=>[id,{...r.pc?.report(),directBytes:r.lanes?.reduce((n,l)=>n+l.directBytes,0)??0,relayBytes:r.lanes?.reduce((n,l)=>n+l.relayBytes,0)??0,replays:r.lanes?.reduce((n,l)=>n+l.replays,0)??0}])),receivedBytes:this.receivedBytes,sentBytes:this.sentBytes});}
  async request(path,body,epoch){
    const response=await fetch(this.origin+path,{method:body?'POST':'GET',redirect:'error',headers:body?{'content-type':'application/json'}:{},body:body?JSON.stringify(body):undefined,signal:this.abort.signal});
    let text='';for await(const chunk of response.body){text+=Buffer.from(chunk).toString();if(Buffer.byteLength(text)>8192)throw Error('Service response exceeds limit');}
    if(epoch!==this.epoch)throw Error('Cancelled');
    let data;try{data=JSON.parse(text);}catch{throw Error('Invalid room service response');}
    if(!response.ok)throw Error(typeof data.error==='string'?data.error.slice(0,160):'Room service request failed');return data;
  }
  async start({service,mode,code,name='DJ',peer,direct=true,iceServers=['stun:stun.l.google.com:19302']}){
    this.stop(false);const epoch=++this.epoch;this.closed=false;this.peer='';this.host='';this.room='';this.delay=500;this.receivedBytes=this.sentBytes=0;this.retiredBulk=bulkTotals();
    this.directSetupError='';
    this.joinedOnce=false;
    this.abort=new AbortController();this.requestTimer=setTimeout(()=>this.abort.abort(),10000);
    try{
      if(!Array.isArray(iceServers)||iceServers.length>8||iceServers.some(url=>typeof url!=='string'||url.length>256||!/^stun:[a-z0-9.:-]+$/i.test(url)))throw Error('Invalid STUN configuration');this.iceServers=iceServers;this.roomDirect=this.directEnabled&&direct!==false;
      this.origin=serviceOrigin(service);this.peer=peer??randomBytes(4).toString('hex');
      if(!peerPattern.test(this.peer)||!['host','join'].includes(mode))throw Error('Invalid room request');
      this.name=String(name).trim().slice(0,32)||'DJ';this.boot=randomBytes(8).toString('hex');this.state('connecting');
      const health=await this.request('/health',null,epoch);if(health.sessionProtocol!==SESSION_PROTOCOL)throw Error(`Incompatible service protocol; requires ${health.sessionProtocol}, this build uses ${SESSION_PROTOCOL}`);
      if(mode==='join'&&!/^[A-Z2-9]{10}$/.test(String(code??'').trim().toUpperCase()))throw Error('Enter the ten-character room code');
      const room=await this.request(mode==='host'?'/v1/sessions':'/v1/resolve',mode==='host'?{}:{code:String(code).trim().toUpperCase()},epoch);
      if(!/^[A-Z2-9]{10}$/.test(room.room)||typeof room.secret!=='string'||room.secret.length>128)throw Error('Invalid room capability');
      this.room=room.room;this.secret=room.secret;this.creator=mode==='host'?room.creator:'';
      clearTimeout(this.requestTimer);this.connect(epoch);
    }catch(e){if(epoch===this.epoch){this.stop(false);this.emit({t:'error',message:e.name==='AbortError'?'Room service timed out':e.message});this.state('failed');}}
  }
  socket(){return new WebSocket(this.origin.replace(/^http/,'ws')+'/signal',{handshakeTimeout:5000,maxPayload:LIMIT,perMessageDeflate:false,followRedirects:false});}
  join(bulk=false){return {t:'join',room:this.room,peer:this.peer,pkey:this.pkey,v:SESSION_PROTOCOL,name:this.name,boot:this.boot,...(bulk?{bulk:true}:{pw:this.secret,creator:this.creator})};}
  connect(epoch){
    if(this.closed||epoch!==this.epoch)return;const ws=this.ws=this.socket();this.state('signaling');
    let signalTimer,pingToken=null;
    const current=()=>ws===this.ws&&!this.closed&&epoch===this.epoch&&ws.readyState===WebSocket.OPEN;
    const schedule=(action,ms)=>{
      clearTimeout(signalTimer);
      signalTimer=setTimeout(()=>{if(current())action();},ms);
      signalTimer.unref();
    };
    const ping=()=>{
      pingToken=randomBytes(8);
      ws.ping(pingToken);
      schedule(()=>this.reconnect(),this.signalPongTimeoutMs);
    };
    ws.on('error',()=>{});
    ws.on('open',()=>{
      if(!current())return;
      this.sendSocket(ws,this.join());
      schedule(()=>{
        if(this.joinedOnce)this.reconnect();
        else this.fail('Room service did not acknowledge room membership');
      },this.signalJoinTimeoutMs);
    });
    ws.on('pong',payload=>{
      if(!current()||!pingToken||!payload.equals(pingToken))return;
      pingToken=null;
      schedule(ping,this.signalPingIntervalMs);
    });
    ws.on('message',(raw,binary)=>{if(ws!==this.ws||this.closed)return;this.receivedBytes+=raw.length;
      if(binary){this.binary(raw);return;}let m;try{m=JSON.parse(raw.toString());}catch{this.fail('Invalid signaling message');return;}if(!object(m))return;
      if(m.t==='refused'){const reasons={appupdate:`Incompatible OpenBooth protocol: service requires ${m.requiredV??SESSION_PROTOCOL}`,full:'Room is full',ended:'Room unavailable',pw:'Room capability rejected',peer:'Peer identity rejected'};this.fail(reasons[m.reason]??'Room join refused');return;}
      if(m.t==='displaced'){this.fail('This room identity was opened elsewhere');return;}
      if(m.t==='joined'){
        if(m.hostV!==SESSION_PROTOCOL||!peerPattern.test(m.hostId)||typeof m.pkey!=='string'||m.pkey.length>128||!Array.isArray(m.others)||m.others.length>3||m.others.some(id=>!peerPattern.test(id)||id===this.peer)||(m.hostId!==this.peer&&!m.others.includes(m.hostId))){this.fail('Invalid or incompatible room membership');return;}
        this.joinedOnce=true;
        pingToken=null;
        schedule(ping,this.signalPingIntervalMs);
        this.pkey=m.pkey;this.host=m.hostId;this.delay=500;this.peers=new Map(m.others.map(id=>[id,{name:String(m.names?.[id]??'DJ').slice(0,32),boot:String(m.boots?.[id]??'').slice(0,32)}]));this.clearDirect();this.directBoot=randomBytes(16).toString('hex');this.state('joined');this.openBulk(epoch);void this.configureDirect(epoch);return;
      }
      if(m.t==='peer-join'&&peerPattern.test(m.peer)&&m.peer!==this.peer){this.peers.set(m.peer,{name:String(m.name??'DJ').slice(0,32),boot:String(m.boot??'').slice(0,32)});this.removeDirect(m.peer);this.state('joined');void this.configureDirect(epoch);return;}
      if(m.t==='peer-leave'){this.removeDirect(m.peer);this.peers.delete(m.peer);this.state('joined');return;}
      if(m.t==='host'&&(m.peer===this.peer||this.peers.has(m.peer))){this.host=m.peer;this.state('joined');return;}
      if(m.t==='relay'&&this.peers.has(m.from)&&object(m.data)){
        if(m.data.t==='syzygy-direct-hello'){
          if(m.data.v===1&&m.data.boot===this.peers.get(m.from).boot&&/^[a-f0-9]{32}$/.test(m.data.nonce)){const member=this.peers.get(m.from);if(member.directNonce!==m.data.nonce)this.removeDirect(m.from);member.directNonce=m.data.nonce;void this.configureDirect(epoch);}return;
        }
        this.emit({t:'relay',from:m.from,data:m.data});
      }
      if(['offer','answer','ice'].includes(m.t))this.acceptDirectSignal(m.from,m.t,m.t==='ice'?m.candidate:m.sdp);
    });
    ws.on('close',()=>{clearTimeout(signalTimer);if(ws!==this.ws||this.closed||epoch!==this.epoch)return;clearTimeout(this.bulkRetry);this.bulk?.terminate();this.bulk=null;this.clearDirect();if(this.phase!=='reconnecting')this.state('reconnecting');this.retry=setTimeout(()=>this.connect(epoch),this.delay);this.delay=Math.min(10000,this.delay*2);});
  }
  openBulk(epoch){
    clearTimeout(this.bulkRetry);this.bulk?.terminate();const ws=this.bulk=this.socket();ws.on('error',()=>{});
    ws.on('open',()=>{if(ws===this.bulk&&epoch===this.epoch)this.sendSocket(ws,this.join(true));});
    ws.on('message',(raw,binary)=>{if(ws===this.bulk&&epoch===this.epoch&&binary){this.receivedBytes+=raw.length;this.binary(raw);}});
    ws.on('close',()=>{if(ws!==this.bulk||this.closed||epoch!==this.epoch)return;this.bulk=null;this.bulkRetry=setTimeout(()=>{if(this.phase==='joined')this.openBulk(epoch);},1000);});
  }
  sendSocket(ws,payload,binary=false){
    const data=binary?payload:JSON.stringify(payload);const bytes=Buffer.byteLength(data);
    if(bytes>LIMIT)throw Error('Room packet exceeds limit');if(ws?.readyState!==WebSocket.OPEN)throw Error('Room is not connected');
    if(ws.bufferedAmount+bytes>8*1024*1024)throw Error('Room send queue is full');this.sentBytes+=bytes;ws.send(data,{binary});
  }
  relay(to,data){if(!this.peers.has(to)||!object(data))throw Error('Unknown room peer or invalid payload');const lane=this.directPeers.get(to)?.lanes?.[0];if(lane)lane.send(1,Buffer.from(JSON.stringify(data)));else this.sendSocket(this.ws,{t:'relay',to,data});}
  sendBinary(to,bytes){if(!this.peers.has(to))throw Error('Unknown room peer');const lane=this.directPeers.get(to)?.lanes?.[1];if(lane){lane.send(2,bytes);return;}this.rawBinary(to,bytes);this.retiredBulk.relayBytes+=bytes.length;}
  rawBinary(to,bytes,control=false){const id=Buffer.from(to);this.sendSocket(!control&&this.bulk?.readyState===WebSocket.OPEN?this.bulk:this.ws,Buffer.concat([Buffer.from([id.length]),id,bytes]),true);}
  binary(raw){const n=raw[0];if(n<4||n>16||raw.length<=n+1)return;const from=raw.subarray(1,n+1).toString();if(this.peers.has(from)){const bytes=raw.subarray(n+1);if(ReliableLane.recognizes(bytes)){for(const lane of this.directPeers.get(from)?.lanes??[])lane.receive(bytes);return;}if(!this.onBinary?.(from,bytes))this.emit({t:'binary',from,data:bytes.toString('base64')});}}
  directPath(){const count=[...this.directPeers.values()].filter(r=>r.pc?.isOpen()).length;return count===0?'relay':count===this.peers.size?'direct':'mixed';}
  // Outbound bulk bytes, including lane framing, ACKs and retransmission.
  // Raw relay sends count the payload before the server's destination prefix.
  transportEvidence(){
    const bulk={...this.retiredBulk};
    const links=[];
    for(const {pc,lanes} of this.directPeers.values()){
      const lane=lanes?.[1];
      if(lane){bulk.directBytes+=lane.directBytes;bulk.relayBytes+=lane.relayBytes;}
      if(pc)links.push(pc.report());
    }
    return {path:this.directPath(),bulk,links,directSetup:this.directSetupEvidence()};
  }
  directSetupEvidence(){
    const links=[...this.peers].map(([peer,member])=>{
      const record=this.directPeers.get(peer);
      return {helloSent:record?.announced===true,helloReceived:!!member.directNonce,connection:record?.pc?.setupEvidence()??null};
    });
    return {enabled:this.roomDirect===true,libraryReady:this.rtcReady,errorStage:this.directSetupError,links};
  }
  removeDirect(peer){const r=this.directPeers.get(peer);if(!r)return;this.directPeers.delete(peer);const bulk=r.lanes?.[1];if(bulk){this.retiredBulk.directBytes+=bulk.directBytes;this.retiredBulk.relayBytes+=bulk.relayBytes;}r.lanes?.forEach(l=>l.close());r.pc?.close();}
  clearDirect(){for(const peer of [...this.directPeers.keys()])this.removeDirect(peer);}
  acceptDirectSignal(peer,type,data){
    const member=this.peers.get(peer);
    if(!this.roomDirect||this.phase!=='joined'||!member?.directNonce)return;
    let record=this.directPeers.get(peer);
    if(record?.pc){record.pc.accept(type,data);return;}

    // Signaling can deliver the offer and first candidates in the same read as
    // the hello, before configureDirect resumes from awaiting the native module.
    const id=laneIdentity(this.peer,this.directBoot,peer,member.directNonce).toString('hex');
    if(!validNativeSignal(type,data,id))return;
    if(type!=='ice'&&type!==(this.peer<peer?'answer':'offer'))return;
    if(!record){record={boot:member.boot};this.directPeers.set(peer,record);}
    if(type==='ice'){
      const candidates=record.earlyCandidates??=[];
      if(candidates.length<64)candidates.push({id,candidate:data.candidate,mid:data.mid});
    }else record.earlyDescription??={type,data:{id,sdp:data.sdp}};
  }
  async configureDirect(epoch){
    if(!this.roomDirect||this.closed||epoch!==this.epoch||this.phase!=='joined'||!this.peers.size)return;
    let stage='load-native-library';
    try{
      this.rtcPromise??=this.rtcLoader();const rtc=await this.rtcPromise;
      if(this.closed||epoch!==this.epoch||this.phase!=='joined')return;
      this.rtcReady=true;
      for(const [peer,member]of this.peers){
        stage='send-hello';
        if(!/^[a-f0-9]{16}$/.test(member.boot))continue;
        let r=this.directPeers.get(peer);if(!r){r={boot:member.boot};this.directPeers.set(peer,r);}
        if(!r.announced){this.sendSocket(this.ws,{t:'relay',to:peer,data:{t:'syzygy-direct-hello',v:1,boot:this.boot,nonce:this.directBoot}});r.announced=true;}
        if(!member.directNonce||r.lanes)continue;
        stage='create-peer';
        r.lanes=[0,1].map(index=>new ReliableLane({identity:laneIdentity(this.peer,this.directBoot+':'+index,peer,member.directNonce+':'+index),relay:packet=>this.rawBinary(peer,packet,index===0),direct:packet=>r.pc?.send(index,packet)??false,deliver:(kind,packet)=>{
          if(kind===1){try{const data=JSON.parse(packet.toString());if(object(data))this.emit({t:'relay',from:peer,data});}catch{}}
          else if(!this.onBinary?.(peer,packet))this.emit({t:'binary',from:peer,data:packet.toString('base64')});
        }}));
        const id=laneIdentity(this.peer,this.directBoot,peer,member.directNonce).toString('hex');
        r.pc=new NativePeer({rtc,id,iceServers:this.iceServers,initiator:this.peer<peer,signal:(type,data)=>{if(this.directPeers.get(peer)===r&&this.phase==='joined')try{this.sendSocket(this.ws,{t:type,to:peer,...(type==='ice'?{candidate:data}:{sdp:data})});}catch{}},receive:(index,packet)=>r.lanes[index].receive(packet),changed:()=>{
          if(this.directPeers.get(peer)!==r)return;
          if(r.pc?.closed)for(const lane of r.lanes)lane.replay();
          if(!this.closed&&this.phase==='joined')this.state('joined');
        }});
        const {earlyDescription,earlyCandidates}=r;
        delete r.earlyDescription;
        delete r.earlyCandidates;
        if(earlyDescription)r.pc.accept(earlyDescription.type,earlyDescription.data);
        for(const candidate of earlyCandidates??[])r.pc.accept('ice',candidate);
      }
    }catch{
      if(!this.closed&&epoch===this.epoch&&this.phase==='joined'&&this.directSetupError!==stage){
        this.directSetupError=stage;
        this.state('joined');
      }
    }
  }
  handoff(peer){if(this.host!==this.peer||!this.peers.has(peer))throw Error('Only room authority can hand off to a connected peer');this.sendSocket(this.ws,{t:'makehost',peer});}
  reconnect(){
    const ws=this.ws;
    if(this.closed||!ws||this.phase==='reconnecting')return;
    // Gate later bridge commands before the socket starts closing, even when
    // reconnect and another command arrived in the same stdin chunk.
    this.state('reconnecting');
    ws.terminate();
  }
  fail(message){this.stop(false);this.emit({t:'error',message});this.state('failed');}
  stop(notify=true){++this.epoch;this.closed=true;this.clearDirect();clearTimeout(this.retry);clearTimeout(this.bulkRetry);clearTimeout(this.requestTimer);this.abort?.abort();this.ws?.terminate();this.bulk?.terminate();this.ws=this.bulk=null;this.secret=this.creator=this.pkey='';this.peers.clear();if(notify)this.state('offline');}
}

export function stdioBridge(){
  let incoming=Buffer.alloc(0),queued=0,ended=false,lifecycle=0;
  function emit(value){if(ended)return;const data=JSON.stringify(value)+'\n';queued+=Buffer.byteLength(data);if(queued>8*1024*1024){ended=true;++lifecycle;client.stop(false);void closeTransfers();process.exitCode=1;process.stdin.destroy();process.stdout.end();return;}process.stdout.write(data,()=>queued-=Buffer.byteLength(data));}
  let transfers=null,transferReady=null,transferEpoch=0,transfersClosing=Promise.resolve();
  const client=new RoomClient(event=>{
    if(transfers&&event.t==='state')transfers.membership(event.phase,event.peers);
    if(transfers&&event.t==='relay'&&transfers.message(event.from,event.data))return;
    emit(event);
  });
  client.onBinary=(from,bytes)=>transfers?.binary(from,bytes)??false;
  const closeTransfers=()=>{++transferEpoch;const pending=transferReady;transferReady=null;transfers=null;const job=pending?pending.then(t=>t.close()):Promise.resolve();transfersClosing=Promise.allSettled([transfersClosing,job]).then(()=>{});return transfersClosing;};
  const getTransfers=async()=>{if(!transferReady)throw Error('Track transfers are not initialized');return transferReady;};
  const configureTransfers=async (root,life)=>{
    await closeTransfers();if(life!==lifecycle||!root)return;const epoch=++transferEpoch;
    transferReady=TrackTransfers.create({root,sendControl:(to,data)=>client.relay(to,data),sendBinary:(to,data)=>client.sendBinary(to,data),emit});
    const result=await transferReady;if(epoch!==transferEpoch){await result.close();throw Error('Track transfer initialization cancelled');}
    transfers=result;transfers.membership(client.phase,[...client.peers.keys()]);
  };
  const command=async m=>{try{
    if(m.t==='start'){const life=++lifecycle;await configureTransfers(m.transferRoot,life);if(life===lifecycle)await client.start(m);}
    else if(m.t==='track-register')await (await getTransfers()).register(m);
    else if(m.t==='track-request')(await getTransfers()).request(m);
    else if(m.t==='track-retry')await (await getTransfers()).retry(m);
    else if(m.t==='track-release')await (await getTransfers()).release(m);
    else if(m.t==='relay'){if(client.phase==='joined'&&client.peers.has(m.to))client.relay(m.to,m.data);else emit({t:'unavailable',to:m.to});}
    else if(m.t==='binary'){if(typeof m.data!=='string'||m.data.length>LIMIT*4/3||!/^[A-Za-z0-9+/]*={0,2}$/.test(m.data)||m.data.length%4)throw Error('Invalid binary payload');if(client.phase==='joined'&&client.peers.has(m.to))client.sendBinary(m.to,Buffer.from(m.data,'base64'));else emit({t:'unavailable',to:m.to});}
    else if(m.t==='transport-evidence')emit({t:'transport-evidence',...client.transportEvidence()});
    else if(m.t==='handoff')client.handoff(m.peer);
    else if(m.t==='reconnect')client.reconnect();
    else if(m.t==='stop'){++lifecycle;client.stop();await closeTransfers();}
    else if(m.t==='quit'){++lifecycle;ended=true;client.stop(false);await closeTransfers();process.stdin.destroy();process.stdout.end();}
    else throw Error('Unknown room command');
  }catch(e){emit({t:m.t?.startsWith('track-')?'track-error':'error',message:e.message,...(m.t==='track-register'?{operation:'register',identity:m.identity,analysisHash:m.analysisHash,requestId:m.requestId}:m.t==='track-request'||m.t==='track-retry'?{operation:'receive',from:m.peer,identity:m.identity,analysisHash:m.analysisHash}:{})});}};
  process.stdin.on('data',chunk=>{incoming=Buffer.concat([incoming,chunk]);if(incoming.length>8*1024*1024){++lifecycle;client.stop(false);void closeTransfers();ended=true;process.stdin.destroy();process.stdout.end();process.exitCode=1;return;}let at;
    while((at=incoming.indexOf(10))>=0){const line=incoming.subarray(0,at);incoming=incoming.subarray(at+1);if(!line.length)continue;try{const m=JSON.parse(line.toString());if(!object(m))throw Error('Invalid command');void command(m);}catch{emit({t:'error',message:'Invalid room command'});}}
  });
  process.stdin.on('end',()=>{++lifecycle;client.stop(false);void closeTransfers().finally(()=>{ended=true;process.stdout.end();});});
  process.stdin.on('error',()=>{++lifecycle;client.stop(false);ended=true;void closeTransfers();});
  emit({t:'ready',protocol:SESSION_PROTOCOL,transport:'native direct peers with authenticated application relay fallback',direct:true,processId:process.pid});
}
if(process.argv[1]&&import.meta.url===pathToFileURL(process.argv[1]).href)stdioBridge();
