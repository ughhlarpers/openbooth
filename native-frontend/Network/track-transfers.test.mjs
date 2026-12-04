import {test} from 'node:test';
import assert from 'node:assert/strict';
import * as fs from 'node:fs/promises';
import path from 'node:path';
import os from 'node:os';
import {createHash,randomBytes} from 'node:crypto';
import {spawn} from 'node:child_process';
import {fileURLToPath} from 'node:url';
import {startPrivateService} from '../../services/private/server.mjs';
import {RoomClient} from './room-client.mjs';
import {TrackTransfers} from './track-transfers.mjs';

const hash=bytes=>createHash('sha256').update(bytes).digest('hex');
async function wait(predicate){const until=Date.now()+12000;while(Date.now()<until){if(await predicate())return;await new Promise(r=>setTimeout(r,10));}throw Error('Timed out waiting for transfer evidence');}
async function setup(sendHook,direct=false){
  const directory=await fs.mkdtemp(path.join(os.tmpdir(),'SyzygyTransferTests-')),service=await startPrivateService({graceMs:1000}),events=[[],[]],transfers=[],clients=[];
  try{
    for(let i=0;i<2;++i){
      const client=new RoomClient(e=>{if(e.t==='state')transfers[i]?.membership(e.phase,e.peers);if(e.t==='relay'&&transfers[i]?.message(e.from,e.data))return;events[i].push(e);},{direct});clients.push(client);
      transfers.push(await TrackTransfers.create({root:path.join(directory,`peer-${i}`),sendControl:(to,m)=>client.relay(to,m),sendBinary:(to,b)=>{if(sendHook)sendHook(i,to,b,()=>client.sendBinary(to,b));else client.sendBinary(to,b);},emit:e=>events[i].push(e)}));
      client.onBinary=(from,b)=>transfers[i].binary(from,b);
    }
    await clients[0].start({service:service.url,mode:'host',peer:'aaaa',iceServers:[]});await wait(()=>clients[0].phase==='joined');await clients[1].start({service:service.url,mode:'join',code:clients[0].room,peer:'bbbb',iceServers:[]});await wait(()=>clients[1].phase==='joined'&&clients[0].peers.has('bbbb'));
    return {directory,service,events,transfers,clients,async close(){for(const c of clients)c.stop(false);await Promise.all(transfers.map(t=>t.close()));await service.close();await fs.rm(directory,{recursive:true,force:true});}};
  }catch(e){for(const c of clients)c.stop(false);await Promise.all(transfers.map(t=>t.close()));await service.close();await fs.rm(directory,{recursive:true,force:true});throw e;}
}
async function fixture(h,name,size=3*1024*1024){
  const audio=randomBytes(size),analysis=Buffer.from(JSON.stringify({bpm:127.5,origin:.231,key:'6A',waveform:randomBytes(200003).toString('base64')}));
  const source=path.join(h.directory,name+'.wav'),file=path.join(h.directory,name+'.json');await fs.writeFile(source,audio);await fs.writeFile(file,analysis);
  const manifest=await h.transfers[0].register({source,analysis:file,identity:hash(audio)});return {manifest,audio,analysis,source,file};
}
const ready=(h,m)=>h.events[1].find(e=>e.t==='track-ready'&&e.identity===m.identity&&e.analysisHash===m.analysisHash);

test('actual service transfers exact audio + authoritative analysis, cache hits avoid bytes, release cleans up',async()=>{
  const h=await setup();try{
    const f=await fixture(h,'track');h.transfers[1].request({peer:'aaaa',...f.manifest});await wait(()=>ready(h,f.manifest));const r=ready(h,f.manifest);
    assert.deepEqual(await fs.readFile(r.source),f.audio);assert.deepEqual(await fs.readFile(r.analysis),f.analysis);assert.equal(r.cached,false);
    const progress=h.events[1].filter(e=>e.t==='track-progress');
    assert.ok(progress.length>0);
    for(const [index,event] of progress.entries()){
      assert.equal(event.from,'aaaa');
      assert.equal(event.identity,f.manifest.identity);
      assert.equal(event.analysisHash,f.manifest.analysisHash);
      assert.ok(Number.isInteger(event.percent)&&event.percent>(progress[index-1]?.percent??0)&&event.percent<100);
      assert.ok(h.events[1].indexOf(event)<h.events[1].indexOf(r));
    }
    assert.ok(!h.events[0].some(e=>e.t==='track-progress'||e.data?.t==='track-progress'));
    assert.equal(h.transfers[1].receivedBytes,f.audio.length+f.analysis.length);assert.ok(r.highWaterBytes<=8*65536&&r.highWaterBytes>0);
    const bytes=h.transfers[1].receivedBytes;h.transfers[1].request({peer:'aaaa',...f.manifest});await wait(()=>h.events[1].some(e=>e.t==='track-ready'&&e.cached));assert.equal(h.transfers[1].receivedBytes,bytes);
    assert.equal(h.events[1].filter(e=>e.t==='track-progress').length,progress.length);
    await wait(()=>!h.transfers[0].sending.size);assert.equal(h.transfers[0].timer,null);assert.equal(h.transfers[1].timer,null);
    assert.ok(h.service.metrics().traffic.binaryRelayPayloadBytes>=bytes);await h.transfers[1].release(f.manifest);assert.deepEqual(await fs.readdir(h.transfers[1].directory),[]);
    assert.deepEqual(await fs.readFile(f.source),f.audio);assert.deepEqual(await fs.readFile(f.file),f.analysis);assert.ok(!h.events.flat().some(e=>e.t==='error'||e.t==='track-error'));
  }finally{await h.close();}
});

test('concurrent files, duplicate chunks and duplicate requests keep bounded queues and one result per pair',async()=>{
  const h=await setup((i,to,b,send)=>{send();if(i===0)send();});try{
    const files=await Promise.all([fixture(h,'one',1024*1024+7),fixture(h,'two',1024*1024+113)]);
    for(const f of files)for(let i=0;i<3;++i)h.transfers[1].request({peer:'aaaa',...f.manifest});
    await wait(()=>files.every(f=>ready(h,f.manifest)));for(const f of files){assert.deepEqual(await fs.readFile(ready(h,f.manifest).source),f.audio);assert.equal(h.events[1].filter(e=>e.t==='track-ready'&&e.identity===f.manifest.identity).length,1);}
    assert.ok(h.transfers[1].highWaterBytes<=16*65536);assert.ok(!h.events.flat().some(e=>e.t==='track-error'));
  }finally{await h.close();}
});

test('corrupted bytes never produce ready files; unsolicited packets and unregistered paths cannot write',async()=>{
  let corrupted=false;const h=await setup((i,to,b,send)=>{if(i===0&&!corrupted){b[b.length-1]^=1;corrupted=true;}send();});try{
    const f=await fixture(h,'corrupt');h.transfers[1].request({peer:'aaaa',...f.manifest});await wait(()=>h.events[1].some(e=>e.t==='track-error'&&/checksum/.test(e.message)));const failure=h.events[1].find(e=>e.t==='track-error'&&/checksum/.test(e.message));assert.equal(failure.operation,'receive');assert.equal(failure.from,'aaaa');
    assert.equal(ready(h,f.manifest),undefined);await wait(()=>!h.transfers[1].downloads.size&&h.transfers[1].pending.size===0);assert.deepEqual(await fs.readdir(h.transfers[1].directory),[]);
    const packet=Buffer.alloc(84);packet.write('SYT1');h.transfers[1].binary('aaaa',packet);h.transfers[0].message('bbbb',{t:'track-read',v:1,id:'1234567890abcdef',kind:'audio',identity:'f'.repeat(64),analysisHash:'e'.repeat(64),source:f.source});
    assert.equal(h.transfers[1].receiving.size,0);assert.equal(h.transfers[0].sending.size,0);assert.deepEqual(await fs.readFile(f.source),f.audio);
    await h.transfers[1].retry({peer:'aaaa',...f.manifest});await wait(()=>ready(h,f.manifest));
    const recovered=ready(h,f.manifest);assert.equal(recovered.cached,false);
    assert.deepEqual(await fs.readFile(recovered.source),f.audio);assert.deepEqual(await fs.readFile(recovered.analysis),f.analysis);
    assert.equal(h.events[1].filter(e=>e.t==='track-error').length,1);
  }finally{await h.close();}
});

test('reconnect re-requests wanted data and close removes partial session files',async()=>{
  let dropped=false,guest;const h=await setup((i,to,b,send)=>{if(i===0&&!dropped&&guest){dropped=true;guest.reconnect();}send();});guest=h.clients[1];try{
    const f=await fixture(h,'reconnect',8*1024*1024);h.transfers[1].request({peer:'aaaa',...f.manifest});await wait(()=>dropped&&ready(h,f.manifest));
    assert.deepEqual(await fs.readFile(ready(h,f.manifest).source),f.audio);assert.ok(h.events[1].some(e=>e.phase==='reconnecting'));
    const folder=h.transfers[1].directory;await h.transfers[1].close();await assert.rejects(fs.stat(folder),{code:'ENOENT'});assert.deepEqual(await fs.readFile(f.source),f.audio);
  }finally{await h.close();}
});

test('a cancelled download write cannot fail the replacement after reconnect',async()=>{
  const root=await fs.mkdtemp(path.join(os.tmpdir(),'SyzygyRetryRace-')),events=[];
  const guest=await TrackTransfers.create({root,sendControl(){},sendBinary(){},emit:e=>events.push(e)});
  let finishWrite,writeStarted;
  const blocked=new Promise(resolve=>{finishWrite=resolve;});
  const started=new Promise(resolve=>{writeStarted=resolve;});
  const audio=Buffer.from('audio fixture'),analysis=Buffer.from('analysis fixture');
  const manifest={identity:hash(audio),analysisHash:hash(analysis),size:audio.length,analysisSize:analysis.length,extension:'.wav'};
  const key=manifest.identity+':'+manifest.analysisHash;
  const offer={t:'track-offer',v:1,...manifest};
  const sendPart=(part,bytes)=>{
    const header=Buffer.alloc(20);
    header.write('SYT1');
    Buffer.from(part.id,'hex').copy(header,4);
    guest.binary('aaaa',Buffer.concat([header,bytes]));
  };
  try{
    guest.membership('joined',['aaaa']);
    guest.message('aaaa',offer);
    guest.request({peer:'aaaa',...manifest});
    await wait(()=>guest.downloads.get(key)?.parts.size===2);
    const old=guest.downloads.get(key);
    const oldAudio=old.parts.get('audio');
    oldAudio.handle.write=async()=>{
      writeStarted();
      await blocked;
      throw Error('Late write failure from the cancelled download');
    };
    sendPart(oldAudio,audio);
    await started;

    guest.membership('reconnecting',[]);
    guest.membership('joined',['aaaa']);
    guest.message('aaaa',offer);
    await wait(()=>guest.downloads.get(key)?.parts.size===2);
    const replacement=guest.downloads.get(key);
    assert.notEqual(replacement,old);
    finishWrite();
    await oldAudio.queue;
    assert.equal(guest.downloads.get(key),replacement,'late failure must keep the replacement active');

    sendPart(replacement.parts.get('audio'),audio);
    sendPart(replacement.parts.get('analysis'),analysis);
    await wait(()=>events.some(e=>e.t==='track-ready'));
    const result=events.find(e=>e.t==='track-ready');
    assert.deepEqual(await fs.readFile(result.source),audio);
    assert.deepEqual(await fs.readFile(result.analysis),analysis);
    await wait(async()=>!(await fs.readdir(guest.directory)).includes(path.basename(old.directory)));
    assert.deepEqual(await fs.readdir(guest.directory),[path.basename(replacement.directory)]);
    assert.ok(!events.some(e=>e.t==='track-error'));
  }finally{
    finishWrite();
    await guest.close();
    await fs.rmdir(root);
  }
});

test('registration rejects mismatched identity and oversized/untrusted manifests',async()=>{
  const h=await setup();try{
    const f=await fixture(h,'limits',10000);await assert.rejects(h.transfers[0].register({source:f.source,analysis:f.file,identity:'0'.repeat(64)}),/Audio changed/);
    const before=h.transfers[1].offers.size;h.transfers[1].message('aaaa',{t:'track-offer',v:1,...f.manifest,size:2**40});h.transfers[1].message('aaaa',{t:'track-offer',v:1,...f.manifest,extension:'../../escape'});assert.equal(h.transfers[1].offers.size,before);
    assert.throws(()=>h.transfers[1].request({peer:'../x',...f.manifest}));
  }finally{await h.close();}
});

test('a new analysis revision reuses verified audio instead of transferring it again',async()=>{
  const h=await setup();try{
    const f=await fixture(h,'revision');h.transfers[1].request({peer:'aaaa',...f.manifest});await wait(()=>ready(h,f.manifest));const before=h.transfers[1].receivedBytes;
    const bytes=Buffer.from(JSON.stringify({bpm:128,origin:.125,key:'6A',authoritativeRevision:2})),analysis=path.join(h.directory,'revision-two.json');await fs.writeFile(analysis,bytes);
    const updated=await h.transfers[0].register({source:f.source,analysis,identity:f.manifest.identity});h.transfers[1].request({peer:'aaaa',...updated});await wait(()=>ready(h,updated));
    const r=ready(h,updated);assert.equal(r.reusedAudio,true);assert.equal(h.transfers[1].receivedBytes-before,bytes.length);assert.deepEqual(await fs.readFile(r.source),f.audio);assert.deepEqual(await fs.readFile(r.analysis),bytes);
  }finally{await h.close();}
});

test('closing during the first chunk removes partial files and prevents late readiness',async()=>{
  const h=await setup();let closing;try{
    const f=await fixture(h,'close-during-transfer',8*1024*1024),folder=h.transfers[1].directory,receive=h.clients[1].onBinary;
    h.clients[1].onBinary=(from,bytes)=>{const used=receive(from,bytes);if(!closing)closing=h.transfers[1].close();return used;};
    h.transfers[1].request({peer:'aaaa',...f.manifest});await wait(()=>!!closing);await h.transfers[1].close();await assert.rejects(fs.stat(folder),{code:'ENOENT'});await closing;
    assert.equal(ready(h,f.manifest),undefined);assert.equal(h.transfers[1].receiving.size,0);assert.equal(h.transfers[1].timer,null);assert.deepEqual(await fs.readFile(f.source),f.audio);
    assert.ok(!h.events[1].some(e=>e.t==='track-progress'));
  }finally{await h.close();}
});

test('out-of-order offsets reject the bundle instead of silently assembling incorrect bytes',async()=>{
  let changed=false;const h=await setup((i,to,b,send)=>{if(i===0&&!changed){b.writeBigUInt64BE(1n,12);changed=true;}send();});try{
    const f=await fixture(h,'order');h.transfers[1].request({peer:'aaaa',...f.manifest});await wait(()=>h.events[1].some(e=>e.t==='track-error'&&/chunk order/.test(e.message)));
    await wait(()=>!h.transfers[1].pending.size);assert.equal(ready(h,f.manifest),undefined);assert.deepEqual(await fs.readdir(h.transfers[1].directory),[]);
  }finally{await h.close();}
});

test('a verified receiver can serve a new DJ after the original uploader leaves',async()=>{
  const h=await setup();try{
    const f=await fixture(h,'succession');h.transfers[1].request({peer:'aaaa',...f.manifest});await wait(()=>ready(h,f.manifest));const code=h.clients[0].room;
    h.clients[0].handoff('bbbb');await wait(()=>h.clients[1].host==='bbbb');h.clients[0].stop(false);await wait(()=>!h.clients[1].peers.has('aaaa'));
    const events=[];h.events.push(events);let transfers;
    const client=new RoomClient(e=>{if(e.t==='state')transfers?.membership(e.phase,e.peers);if(e.t==='relay'&&transfers?.message(e.from,e.data))return;events.push(e);});h.clients.push(client);
    transfers=await TrackTransfers.create({root:path.join(h.directory,'peer-2'),sendControl:(to,m)=>client.relay(to,m),sendBinary:(to,b)=>client.sendBinary(to,b),emit:e=>events.push(e)});h.transfers.push(transfers);client.onBinary=(from,b)=>transfers.binary(from,b);
    await client.start({service:h.service.url,mode:'join',code,peer:'cccc'});await wait(()=>client.phase==='joined');transfers.request({peer:'bbbb',...f.manifest});await wait(()=>events.some(e=>e.t==='track-ready'));
    const r=events.find(e=>e.t==='track-ready');assert.deepEqual(await fs.readFile(r.source),f.audio);assert.deepEqual(await fs.readFile(r.analysis),f.analysis);assert.equal(client.host,'bbbb');assert.ok(h.transfers[1].sentBytes>=f.audio.length+f.analysis.length);
  }finally{await h.close();}
});

test('stdio start followed immediately by quit cannot revive a room or orphan temporary files',async()=>{
  const root=await fs.mkdtemp(path.join(os.tmpdir(),'SyzygyTransferStopTests-')),service=await startPrivateService();
  const child=spawn(process.execPath,[fileURLToPath(new URL('./room-client.mjs',import.meta.url))],{windowsHide:true});let stdout='',stderr='';child.stdout.on('data',b=>stdout+=b);child.stderr.on('data',b=>stderr+=b);
  try{
    const exited=new Promise((resolve,reject)=>{child.once('error',reject);child.once('exit',resolve);});
    child.stdin.write(JSON.stringify({t:'start',service:service.url,mode:'host',peer:'aaaa',transferRoot:root})+'\n'+JSON.stringify({t:'quit'})+'\n');
    assert.equal(await Promise.race([exited,new Promise((_,reject)=>{const timer=setTimeout(()=>reject(Error('Child did not exit')),3000);timer.unref();})]),0);
    assert.equal(stderr,'');assert.ok(!stdout.includes('"phase":"joined"'));assert.deepEqual(await fs.readdir(root),[]);
  }finally{child.kill();await service.close();await fs.rm(root,{recursive:true,force:true});}
});

test('registration binds the requested analysis revision and returns attempt identity only locally',async()=>{
  const h=await setup();try{
    const f=await fixture(h,'registration-revision',4096);
    await assert.rejects(h.transfers[0].register({source:f.source,analysis:f.file,identity:f.manifest.identity,analysisHash:'0'.repeat(64),requestId:'stale-analysis'}),/Analysis changed/);
    const count=h.events[0].filter(e=>e.t==='track-registered').length;
    const manifest=await h.transfers[0].register({source:f.source,analysis:f.file,identity:f.manifest.identity,analysisHash:f.manifest.analysisHash,requestId:'attempt-2'});
    assert.equal(h.events[0].filter(e=>e.t==='track-registered').length,count+1);
    assert.equal(h.events[0].at(-1).requestId,'attempt-2');assert.ok(!('requestId' in manifest));
    assert.deepEqual(manifest,f.manifest);
  }finally{await h.close();}
});

test('manual retry validates before mutation and replaces the owned cache before requesting fresh bytes',async()=>{
  const h=await setup();try{
    const f=await fixture(h,'retry-cache',1024*1024+97),request={peer:'aaaa',identity:f.manifest.identity,analysisHash:f.manifest.analysisHash};
    h.transfers[1].request(request);await wait(()=>ready(h,f.manifest));const first=ready(h,f.manifest);
    await assert.rejects(h.transfers[1].retry({...request,peer:'invalid peer'}),/Invalid track retry/);
    assert.deepEqual(await fs.readFile(first.source),f.audio);
    await h.transfers[1].retry(request);
    await wait(()=>h.events[1].filter(e=>e.t==='track-ready'&&e.identity===f.manifest.identity).length===2);
    const second=h.events[1].filter(e=>e.t==='track-ready'&&e.identity===f.manifest.identity).at(-1);
    assert.equal(second.cached,false);assert.notEqual(second.source,first.source);
    await assert.rejects(fs.stat(first.source),/ENOENT/);assert.deepEqual(await fs.readFile(second.source),f.audio);assert.deepEqual(await fs.readFile(second.analysis),f.analysis);
    assert.deepEqual(await fs.readFile(f.source),f.audio);assert.deepEqual(await fs.readFile(f.file),f.analysis);
  }finally{await h.close();}
});

test('actual stdio registration failure and retry preserve hash pair and distinct request IDs',async()=>{
  const root=await fs.mkdtemp(path.join(os.tmpdir(),'SyzygyRegistrationTests-')),service=await startPrivateService();
  const child=spawn(process.execPath,[fileURLToPath(new URL('./room-client.mjs',import.meta.url))],{windowsHide:true});let pending='',stderr='';const events=[];
  child.stdout.on('data',bytes=>{pending+=bytes;let at;while((at=pending.indexOf('\n'))>=0){events.push(JSON.parse(pending.slice(0,at)));pending=pending.slice(at+1);}});child.stderr.on('data',b=>stderr+=b);
  const send=m=>child.stdin.write(JSON.stringify(m)+'\n');
  try{
    const exited=new Promise((resolve,reject)=>{child.once('error',reject);child.once('exit',resolve);});
    send({t:'start',service:service.url,mode:'host',peer:'aaaa',transferRoot:root});await wait(()=>events.some(e=>e.t==='state'&&e.phase==='joined'));
    const audio=Buffer.from('owned registration fixture'),analysis=Buffer.from('{"fixture":true}'),source=path.join(root,'owned.wav'),file=path.join(root,'owned.json');
    await fs.writeFile(source,audio);await fs.writeFile(file,analysis);const identity=hash(audio),analysisHash=hash(analysis);
    send({t:'track-register',source:path.join(root,'missing.wav'),analysis:file,identity,analysisHash,requestId:'attempt-1'});
    await wait(()=>events.some(e=>e.t==='track-error'&&e.requestId==='attempt-1'));
    const failure=events.find(e=>e.requestId==='attempt-1');assert.equal(failure.operation,'register');assert.equal(failure.identity,identity);assert.equal(failure.analysisHash,analysisHash);assert.match(failure.message,/ENOENT/);
    send({t:'track-register',source,analysis:file,identity,analysisHash,requestId:'attempt-2'});
    await wait(()=>events.some(e=>e.t==='track-registered'&&e.requestId==='attempt-2'));
    assert.equal(events.find(e=>e.requestId==='attempt-2').analysisHash,analysisHash);assert.equal(events.filter(e=>e.t==='track-error').length,1);
    send({t:'quit'});await exited;assert.equal(stderr,'');
  }finally{
    if(child.exitCode===null){child.kill();await new Promise(resolve=>child.once('exit',resolve));}await service.close();
    assert.equal(path.dirname(root),path.resolve(os.tmpdir()));assert.ok(path.basename(root).startsWith('SyzygyRegistrationTests-'));await fs.rm(root,{recursive:true,force:true});
  }
});


test('native direct transfers preserve exact files and live controls through accepted-packet loss and relay handover',async()=>{
  const h=await setup(null,true);try{
    await wait(()=>h.clients.every(c=>c.directPath()==='direct'));
    const f=await fixture(h,'direct-handover',8*1024*1024+113),sender=h.clients[0],receiver=h.clients[1];
    const peer=sender.directPeers.get('bbbb').pc,original=peer.send.bind(peer);let dropped=false;
    peer.send=(index,packet)=>{if(index===1&&!dropped){dropped=true;setImmediate(()=>peer.close());return true;}return original(index,packet);};
    h.transfers[1].request({peer:'aaaa',...f.manifest});
    sender.relay('bbbb',{t:'live-control',value:.75});await wait(()=>h.events[1].some(e=>e.data?.t==='live-control'));
    await wait(()=>dropped&&ready(h,f.manifest));const r=ready(h,f.manifest);
    assert.deepEqual(await fs.readFile(r.source),f.audio);assert.deepEqual(await fs.readFile(r.analysis),f.analysis);
    assert.equal(h.events[1].filter(e=>e.t==='track-ready'&&e.identity===f.manifest.identity).length,1);
    assert.equal(h.events[1].filter(e=>e.data?.t==='live-control').length,1);
    assert.ok(!h.events.flat().some(e=>e.t==='error'||e.t==='track-error'));
    assert.ok(h.transfers[1].highWaterBytes<=8*65536);
    await wait(()=>sender.directPeers.get('bbbb').lanes.every(l=>l.pending.size===0));
    assert.equal(sender.directPath(),'relay');assert.ok(sender.directPeers.get('bbbb').lanes.some(l=>l.replays>0));
  }finally{await h.close();}
});
