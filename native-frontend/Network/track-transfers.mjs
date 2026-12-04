import {createReadStream} from 'node:fs';
import * as fs from 'node:fs/promises';
import path from 'node:path';
import {createHash,randomBytes} from 'node:crypto';

const HASH=/^[a-f0-9]{64}$/,PEER=/^[a-z0-9]{4,16}$/;
const EXT=new Set(['.wav','.mp3','.flac','.aif','.aiff','.ogg']);
const CHUNK=65536,WINDOW=4*CHUNK,MAX_AUDIO=512*1024*1024,MAX_ANALYSIS=16*1024*1024;
const PROGRESS_INTERVAL_MS=250;
const MAGIC=Buffer.from('SYT1');
const keyOf=m=>`${m.identity}:${m.analysisHash}`;
const validKey=m=>HASH.test(m?.identity)&&HASH.test(m?.analysisHash);
const digest=async file=>{const hash=createHash('sha256');for await(const bytes of createReadStream(file,{highWaterMark:CHUNK}))hash.update(bytes);return hash.digest('hex');};
const validSize=(n,max)=>Number.isSafeInteger(n)&&n>0&&n<=max;
const sameManifest=(a,b)=>a.identity===b.identity&&a.analysisHash===b.analysisHash&&a.size===b.size&&a.analysisSize===b.analysisSize&&a.extension===b.extension;

// Only local stdio registration supplies source paths. Peers can request an
// explicitly registered hash pair, never a path. Binary packets are consumed
// inside the helper, without base64/JSON copies through the native UI process.
export class TrackTransfers {
  static async create({root,...options}){
    if(typeof root!=='string'||!path.isAbsolute(root))throw Error('Transfer root must be an absolute local directory');
    await fs.mkdir(root,{recursive:true});const directory=await fs.mkdtemp(path.join(root,'transfers-'));
    return new TrackTransfers({...options,directory});
  }
  constructor({directory,sendControl,sendBinary,emit}){
    this.directory=directory;this.sendControl=sendControl;this.sendBinary=sendBinary;this.emit=emit;
    this.registered=new Map();this.offers=new Map();this.wanted=new Map();this.downloads=new Map();this.completed=new Map();this.sending=new Map();this.receiving=new Map();this.peers=new Set();this.closed=false;
    this.sendAt=0;this.sentBytes=0;this.receivedBytes=0;this.highWaterBytes=0;this.timer=null;this.pending=new Set();
  }
  task(promise){this.pending.add(promise);promise.catch(e=>{if(!this.closed)this.emit({t:'track-error',message:e.message});}).finally(()=>this.pending.delete(promise));return promise;}
  control(peer,message){if(!this.closed&&this.peers.has(peer))try{this.sendControl(peer,message);return true;}catch{}return false;}
  offer(peer,item){this.control(peer,{t:'track-offer',v:1,...item.manifest});}
  async register({source,analysis,identity,analysisHash:expectedAnalysisHash,requestId}){
    if(this.closed)throw Error('Transfers closed');
    if(!HASH.test(identity)||![source,analysis].every(p=>typeof p==='string'&&path.isAbsolute(p)))throw Error('Invalid local track registration');
    if(expectedAnalysisHash!==undefined&&!HASH.test(expectedAnalysisHash))throw Error('Invalid expected analysis identity');
    if(requestId!==undefined&&(typeof requestId!=='string'||requestId.length<1||requestId.length>128))throw Error('Invalid registration request identity');
    const [audioStat,analysisStat]=await Promise.all([fs.stat(source),fs.stat(analysis)]);const extension=path.extname(source).toLowerCase();
    if(!audioStat.isFile()||!analysisStat.isFile()||!validSize(audioStat.size,MAX_AUDIO)||!validSize(analysisStat.size,MAX_ANALYSIS)||!EXT.has(extension))throw Error('Unsupported or oversized transfer source');
    const [actual,analysisHash]=await Promise.all([digest(source),digest(analysis)]);
    if(this.closed)return;if(actual!==identity)throw Error('Audio changed before transfer registration');
    if(expectedAnalysisHash!==undefined&&analysisHash!==expectedAnalysisHash)throw Error('Analysis changed before transfer registration');
    const manifest={identity,analysisHash,size:audioStat.size,analysisSize:analysisStat.size,extension};const key=keyOf(manifest);
    if(!this.registered.has(key)&&this.registered.size>=128)throw Error('Release unused track registrations before loading more');
    this.registered.set(key,{manifest,source,analysis});for(const peer of this.peers)this.offer(peer,this.registered.get(key));
    this.emit({t:'track-registered',...manifest,...(requestId?{requestId}:{})});return manifest;
  }
  membership(phase,peers){
    const next=phase==='joined'?new Set(peers):new Set();
    const added=[...next].filter(p=>!this.peers.has(p));this.peers=next;
    for(const [id,s]of this.sending)if(!next.has(s.peer))this.task(this.stopSend(id));
    for(const [key,d]of this.downloads)if(!next.has(d.peer))this.task(this.failDownload(key,'Peer disconnected',false));
    for(const key of this.offers.keys())if(!next.has(key.split(':')[0]))this.offers.delete(key);
    for(const peer of added){for(const item of this.registered.values())this.offer(peer,item);for(const item of this.completed.values())this.offer(peer,item);for(const wanted of this.wanted.values())if(wanted.peer===peer||wanted.discover)this.query(peer,wanted);}
    for(const [key,wanted] of this.wanted)if(wanted.discover)this.task(this.begin(key));
  }
  query(peer,{identity,analysisHash}){this.control(peer,{t:'track-query',identity,analysisHash});}
  request({peer,identity,analysisHash,discover=false}){
    if(this.closed||!PEER.test(peer)||!validKey({identity,analysisHash}))throw Error('Invalid track request');
    const key=keyOf({identity,analysisHash});if(this.wanted.size>=16&&!this.wanted.has(key))throw Error('Too many requested tracks');
    const wanted={peer,identity,analysisHash,discover:discover===true};
    this.wanted.set(key,wanted);
    if(this.completed.has(key)){this.ready(this.completed.get(key),true);return;}
    const active=this.downloads.get(key);
    if(active&&wanted.discover)active.requestedFrom=peer;
    for(const source of wanted.discover?this.peers:[peer])this.query(source,wanted);
    this.task(this.begin(key));
  }
  async retry({peer,identity,analysisHash,discover=false}){
    if(this.closed||!PEER.test(peer)||!validKey({identity,analysisHash}))throw Error('Invalid track retry');
    // Release must finish before request can observe completed/cache state.
    await this.release({identity,analysisHash});if(this.closed)return;
    this.request({peer,identity,analysisHash,discover});
  }
  async begin(key){
    if(this.closed||this.downloads.has(key)||this.completed.has(key))return;
    const wanted=this.wanted.get(key);if(!wanted)return;
    const hasOffer=peer=>this.peers.has(peer)&&this.offers.has(`${peer}:${key}`);
    const peer=hasOffer(wanted.peer)?wanted.peer:wanted.discover?[...this.peers].find(hasOffer):undefined;
    if(!peer)return;
    const offer=this.offers.get(`${peer}:${key}`);
    if(this.downloads.size>=4){this.emit({t:'track-error',operation:'receive',from:wanted.peer,identity:wanted.identity,analysisHash:wanted.analysisHash,message:'Too many simultaneous track downloads'});return;}
    const d={peer,requestedFrom:wanted.peer,manifest:offer,parts:new Map(),directory:'',closed:false,started:performance.now(),progressAt:-Infinity,percent:0};this.downloads.set(key,d);
    try{
      d.directory=await fs.mkdtemp(path.join(this.directory,'bundle-'));
      if(d.closed||this.closed){await fs.rm(d.directory,{recursive:true,force:true});return;}
      const cached=[...this.registered.values(),...this.completed.values()].find(item=>item.manifest.identity===offer.identity&&item.manifest.size===offer.size);
      if(cached){
        const file=path.join(d.directory,`audio${offer.extension}`);await fs.copyFile(cached.source,file);
        if(await digest(file)!==offer.identity)throw Error('Cached audio changed before reuse');
        if(d.closed||this.closed){await fs.rm(d.directory,{recursive:true,force:true});return;}
        d.parts.set('audio',{file,done:true,queue:Promise.resolve(),closed:false});d.reusedAudio=true;
      }
      for(const kind of cached?['analysis']:['audio','analysis']){
        const id=randomBytes(8).toString('hex'),file=path.join(d.directory,kind==='audio'?`audio${offer.extension}`:'analysis.json');
        const s={id,key,kind,peer:d.peer,file,partial:file+'.part',size:kind==='audio'?offer.size:offer.analysisSize,expected:kind==='audio'?offer.identity:offer.analysisHash,written:0,queuedEnd:0,queuedBytes:0,queuedPackets:0,held:new Map(),hash:createHash('sha256'),queue:Promise.resolve(),closed:false,last:performance.now()};
        s.handle=await fs.open(s.partial,'wx');
        if(d.closed||this.closed){await s.handle.close();await fs.rm(s.partial,{force:true});return;}
        this.receiving.set(id,s);d.parts.set(kind,s);this.control(d.peer,{t:'track-read',v:1,id,kind,identity:offer.identity,analysisHash:offer.analysisHash});
      }this.arm();
    }catch(e){if(this.downloads.get(key)===d)await this.failDownload(key,e.message);}
  }
  message(peer,m){
    if(typeof m?.t!=='string'||!m.t.startsWith('track-'))return false;
    if(this.closed||!this.peers.has(peer))return true;
    if(m.t==='track-offer'){
      if(m.v!==1||!validKey(m)||!validSize(m.size,MAX_AUDIO)||!validSize(m.analysisSize,MAX_ANALYSIS)||!EXT.has(m.extension))return true;
      const manifest={identity:m.identity,analysisHash:m.analysisHash,size:m.size,analysisSize:m.analysisSize,extension:m.extension},key=keyOf(manifest),offerKey=`${peer}:${key}`;
      if(!this.offers.has(offerKey)&&this.offers.size>=128)return true;
      const previous=this.offers.get(offerKey);if(previous&&!sameManifest(previous,manifest))return true;
      this.offers.set(offerKey,manifest);this.emit({t:'track-offer',from:peer,...manifest});
      const wanted=this.wanted.get(key);if(wanted&&(wanted.peer===peer||wanted.discover))this.task(this.begin(key));
    }else if(m.t==='track-query'&&validKey(m)){
      const item=this.registered.get(keyOf(m))??this.completed.get(keyOf(m));if(item)this.offer(peer,item);
    }else if(m.t==='track-read')this.task(this.startSend(peer,m));
    else if(m.t==='track-ack'){
      const s=this.sending.get(m.id);if(s?.peer===peer&&Number.isSafeInteger(m.offset)&&m.offset>=s.acked&&m.offset<=s.sent){s.acked=m.offset;s.last=performance.now();if(s.acked===s.size)this.task(this.stopSend(m.id));else this.task(this.pump(s));}
    }else if(m.t==='track-cancel'){
      const s=this.sending.get(m.id);if(s?.peer===peer)this.task(this.stopSend(m.id));
      const r=this.receiving.get(m.id);if(r?.peer===peer)this.task(this.failDownload(r.key,'Peer could not transfer track'));
    }return true;
  }
  async startSend(peer,m){
    if(m.v!==1||!/^[a-f0-9]{16}$/.test(m.id)||!validKey(m)||!['audio','analysis'].includes(m.kind)||this.sending.has(m.id))return;
    const item=this.registered.get(keyOf(m))??this.completed.get(keyOf(m));
    if(!item||this.sending.size>=8){this.control(peer,{t:'track-cancel',id:m.id});return;}
    const file=m.kind==='audio'?item.source:item.analysis;
    const s={id:m.id,peer,key:keyOf(m),file,size:m.kind==='audio'?item.manifest.size:item.manifest.analysisSize,sent:0,acked:0,pumping:false,closed:false,last:performance.now()};
    this.sending.set(s.id,s);
    try{s.handle=await fs.open(file,'r');if(this.closed||s.closed){await s.handle.close();return;}this.arm();await this.pump(s);}
    catch{this.control(peer,{t:'track-cancel',id:s.id});await this.stopSend(s.id);}
  }
  async pace(s,amount){
    // Share one bounded upload rate across every deck/part. Per-stream credit
    // alone can burst several cold loads past the relay's socket rate limit.
    const now=performance.now(),due=Math.max(now,this.sendAt);this.sendAt=due+amount*1000/(8*1024*1024);
    if(due>now)await new Promise(resolve=>{s.paceResolve=resolve;s.paceTimer=setTimeout(()=>{s.paceTimer=null;s.paceResolve=null;resolve();},Math.ceil(due-now));});
  }
  async pump(s){
    if(s.closed||s.pumping||!s.handle)return;s.pumping=true;
    try{while(!s.closed&&!this.closed&&s.sent<s.size&&s.sent-s.acked<WINDOW){
      const amount=Math.min(CHUNK,s.size-s.sent);await this.pace(s,amount);if(s.closed||this.closed)break;const packet=Buffer.allocUnsafe(20+amount);MAGIC.copy(packet);Buffer.from(s.id,'hex').copy(packet,4);packet.writeBigUInt64BE(BigInt(s.sent),12);
      const {bytesRead}=await s.handle.read(packet,20,amount,s.sent);if(s.closed||this.closed)break;if(bytesRead!==amount)throw Error('Source changed during transfer');
      s.sent+=amount;this.sendBinary(s.peer,packet);this.sentBytes+=amount;
    }}catch{this.control(s.peer,{t:'track-cancel',id:s.id});await this.stopSend(s.id);}finally{s.pumping=false;}
  }
  binary(peer,packet){
    if(packet.length<4||!packet.subarray(0,4).equals(MAGIC))return false;
    if(this.closed||packet.length<=20||packet.length>20+CHUNK||!this.peers.has(peer))return true;
    const id=packet.subarray(4,12).toString('hex'),s=this.receiving.get(id);if(!s||s.closed||s.peer!==peer)return true;
    const offset=Number(packet.readBigUInt64BE(12)),bytes=packet.subarray(20);
    if(!Number.isSafeInteger(offset)||offset<0||offset+bytes.length>s.size){this.task(this.failDownload(s.key,'Invalid track chunk order or length'));return true;}
    if(offset+bytes.length<=s.queuedEnd){this.control(peer,{t:'track-ack',id,offset:s.written});return true;}
    // The control and bulk WebSockets are each ordered, but switching lanes
    // can deliver a later chunk first. Reassemble only the existing credit
    // window, rather than failing a valid transfer or growing a backlog.
    const duplicate=s.held.get(offset);if(duplicate){if(!duplicate.equals(bytes))this.task(this.failDownload(s.key,'Conflicting duplicate track chunk'));return true;}
    if(offset<s.queuedEnd||offset+bytes.length>s.written+WINDOW||s.queuedBytes+bytes.length>WINDOW||s.queuedPackets>=64||[...s.held].some(([at,b])=>offset<at+b.length&&at<offset+bytes.length)){this.task(this.failDownload(s.key,'Invalid track chunk order or length'));return true;}
    s.held.set(offset,bytes);s.queuedBytes+=bytes.length;++s.queuedPackets;s.last=performance.now();this.highWaterBytes=Math.max(this.highWaterBytes,[...this.receiving.values()].reduce((n,r)=>n+r.queuedBytes,0));
    while(s.held.has(s.queuedEnd)){const next=s.held.get(s.queuedEnd);s.held.delete(s.queuedEnd);s.queuedEnd+=next.length;this.writeChunk(s,next);}
    this.arm();return true;
  }
  writeChunk(s,bytes){
    const {id,peer}=s;
    const attempt=this.downloads.get(s.key);
    s.queue=s.queue.then(async()=>{
      if(s.closed||this.closed)return;let at=0;
      while(at<bytes.length){const {bytesWritten}=await s.handle.write(bytes,at,bytes.length-at,s.written+at);if(!bytesWritten)throw Error('Cannot write temporary track');at+=bytesWritten;}
      if(s.closed||this.closed)return;s.hash.update(bytes);s.written+=bytes.length;this.receivedBytes+=bytes.length;s.queuedBytes-=bytes.length;--s.queuedPackets;s.last=performance.now();
      this.reportProgress(attempt,s.last);
      if(s.written===s.size){
        if(s.hash.digest('hex')!==s.expected)throw Error('Track checksum mismatch');
        await s.handle.close();s.handle=null;await fs.rename(s.partial,s.file);s.done=true;this.receiving.delete(id);
        // A cancelled attempt can still finish a pending disk operation after
        // reconnect. Only the attempt that queued the write can publish it.
        if(s.closed||this.closed||this.downloads.get(s.key)!==attempt)return;
        if(attempt.parts.size===2&&[...attempt.parts.values()].every(p=>p.done)){
          const item={manifest:attempt.manifest,from:attempt.peer,source:attempt.parts.get('audio').file,analysis:attempt.parts.get('analysis').file,directory:attempt.directory,elapsedMs:performance.now()-attempt.started,reusedAudio:!!attempt.reusedAudio};
          this.completed.set(s.key,item);this.downloads.delete(s.key);this.ready(item,false);
        }
      }this.control(peer,{t:'track-ack',id,offset:s.written});this.disarm();
    }).catch(e=>{if(this.downloads.get(s.key)===attempt)this.task(this.failDownload(s.key,e.message));});
  }
  reportProgress(attempt,now){
    if(now-attempt.progressAt<PROGRESS_INTERVAL_MS)return;
    const {identity,analysisHash,size,analysisSize}=attempt.manifest;
    const audio=attempt.reusedAudio?size:attempt.parts.get('audio')?.written??0;
    const analysis=attempt.parts.get('analysis')?.written??0;
    // This is a local worker event. Readiness still requires both hashes.
    const percent=Math.min(99,Math.floor(100*(audio+analysis)/(size+analysisSize)));
    if(percent<=attempt.percent)return;
    attempt.percent=percent;
    attempt.progressAt=now;
    this.emit({t:'track-progress',from:attempt.peer,requestedFrom:attempt.requestedFrom,identity,analysisHash,percent});
  }
  ready(item,cached){this.emit({t:'track-ready',...item.manifest,from:item.from,source:item.source,analysis:item.analysis,cached,reusedAudio:!!item.reusedAudio,elapsedMs:cached?0:item.elapsedMs,receivedBytes:this.receivedBytes,sentBytes:this.sentBytes,highWaterBytes:this.highWaterBytes});}
  async stopSend(id){const s=this.sending.get(id);if(!s)return;s.closed=true;this.sending.delete(id);clearTimeout(s.paceTimer);s.paceResolve?.();s.paceTimer=s.paceResolve=null;this.disarm();if(s.handle){await s.handle.close().catch(()=>{});s.handle=null;}}
  async failDownload(key,message,report=true){
    const d=this.downloads.get(key);if(!d)return;d.closed=true;this.downloads.delete(key);
    for(const s of d.parts.values()){s.closed=true;s.held?.clear();if(s.id){this.receiving.delete(s.id);this.control(s.peer,{t:'track-cancel',id:s.id});}}
    await Promise.allSettled([...d.parts.values()].map(async s=>{await s.queue;if(s.handle){await s.handle.close().catch(()=>{});s.handle=null;}}));
    if(d.directory)await fs.rm(d.directory,{recursive:true,force:true});if(report&&!this.closed&&!this.downloads.has(key)&&!this.completed.has(key))this.emit({t:'track-error',operation:'receive',from:d.peer,requestedFrom:d.requestedFrom,identity:d.manifest.identity,analysisHash:d.manifest.analysisHash,message});this.disarm();
  }
  async release({identity,analysisHash}){
    if(!validKey({identity,analysisHash}))throw Error('Invalid track release');const key=keyOf({identity,analysisHash});this.wanted.delete(key);this.registered.delete(key);await this.failDownload(key,'Released',false);
    await Promise.allSettled([...this.sending.values()].filter(s=>s.key===key).map(s=>{this.control(s.peer,{t:'track-cancel',id:s.id});return this.stopSend(s.id);}));
    const item=this.completed.get(key);if(item){this.completed.delete(key);if(item.directory)await fs.rm(item.directory,{recursive:true,force:true});}
  }
  arm(){if(!this.timer&&!this.closed)this.timer=setInterval(()=>{const now=performance.now();for(const [id,s]of this.sending)if(now-s.last>15000)this.task(this.stopSend(id));for(const [key,d]of this.downloads)if([...d.parts.values()].some(s=>!s.done&&now-s.last>15000))this.task(this.failDownload(key,'Track transfer timed out'));this.disarm();},250);}
  disarm(){if(!this.sending.size&&!this.receiving.size){clearInterval(this.timer);this.timer=null;}}
  async close(){
    if(this.closing)return this.closing;this.closed=true;
    this.closing=(async()=>{
      clearInterval(this.timer);this.timer=null;
      await Promise.allSettled([...this.sending.keys()].map(id=>this.stopSend(id)));
      await Promise.allSettled([...this.downloads.keys()].map(key=>this.failDownload(key,'Closed',false)));
      await Promise.allSettled([...this.pending]);await fs.rm(this.directory,{recursive:true,force:true});
      this.registered.clear();this.offers.clear();this.wanted.clear();this.completed.clear();
    })();return this.closing;
  }
}
