// Deterministic transfer-window reordering with real files and checksums.
import {TrackTransfers} from '../Network/track-transfers.mjs';
import * as fs from 'node:fs/promises';
import path from 'node:path';
import {createHash} from 'node:crypto';
const out=path.resolve(process.argv[2]);await fs.mkdir(out,{recursive:true});
const digest=b=>createHash('sha256').update(b).digest('hex');
const audio=Buffer.alloc(13*65536+123);for(let i=0;i<audio.length;++i)audio[i]=(i*17+3)%251;
const analysis=Buffer.from(JSON.stringify({bpm:126,firstBeatSec:.12,key:'6A'}));
const source=path.join(out,'track.wav'),metadata=path.join(out,'analysis.json');await fs.writeFile(source,audio);await fs.writeFile(metadata,analysis);
let a,b,ready,failed;const batches=new Map(),timers=new Set(),errors=[];let reverseWindows=0,duplicates=0;
const flush=id=>{const batch=batches.get(id);if(!batch)return;batches.delete(id);if(batch.length>1)++reverseWindows;for(const packet of batch.reverse()){b.binary('aaaa',packet);b.binary('aaaa',packet);++duplicates;}};
try{
 a=await TrackTransfers.create({root:path.join(out,'sender'),sendControl:(_,m)=>b.message('aaaa',m),sendBinary:(_,packet)=>{const id=packet.subarray(4,12).toString('hex');if(!batches.has(id)){batches.set(id,[]);const timer=setTimeout(()=>{timers.delete(timer);flush(id);},15);timers.add(timer);}batches.get(id).push(Buffer.from(packet));},emit:e=>{if(e.t==='track-error'){errors.push(e);failed=e.message;}}});
 b=await TrackTransfers.create({root:path.join(out,'receiver'),sendControl:(_,m)=>a.message('bbbb',m),sendBinary:()=>{},emit:e=>{if(e.t==='track-ready')ready=e;if(e.t==='track-error'){errors.push(e);failed=e.message;}}});
 a.membership('joined',['bbbb']);b.membership('joined',['aaaa']);const manifest=await a.register({source,analysis:metadata,identity:digest(audio)});b.request({peer:'aaaa',...manifest});
 const deadline=performance.now()+5000;while(!ready&&!failed&&performance.now()<deadline)await new Promise(r=>setTimeout(r,5));
 if(failed||!ready)throw Error(failed??'Transfer stalled');
 if(!audio.equals(await fs.readFile(ready.source))||!analysis.equals(await fs.readFile(ready.analysis)))throw Error('Reassembly changed bytes');
 if(reverseWindows<2||b.highWaterBytes>2*4*65536||b.receivedBytes!==audio.length+analysis.length)throw Error('Reordering or bounded-memory assertion failed');
 const result={status:'PASS',reverseWindows,duplicates,receivedBytes:b.receivedBytes,highWaterBytes:b.highWaterBytes,scope:'Two in-process native transfer helpers, actual filesystem writes/hashes; reversed credit windows and duplicate packets, no network/audio devices'};await fs.writeFile(path.join(out,'result.json'),JSON.stringify(result,null,2));console.log(JSON.stringify(result));
}catch(e){await fs.writeFile(path.join(out,'result.json'),JSON.stringify({status:'FAIL',error:e.message,errors},null,2));throw e;}
finally{for(const timer of timers)clearTimeout(timer);await Promise.allSettled([a?.close(),b?.close()]);}
