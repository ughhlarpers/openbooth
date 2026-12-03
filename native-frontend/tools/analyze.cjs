// Desktop-worker adapter only. analysis-worker.cjs contains the exact ordered
// production analysis source emitted by build.py, not a replacement algorithm.
'use strict';
const fs=require('node:fs'),path=require('node:path');
const {Worker}=require('node:worker_threads');
const [pcm,rateText,framesText,channelsText,identity,destination,mode='full']=process.argv.slice(2);
const rate=Number(rateText),frames=Number(framesText),channels=Number(channelsText);
if(!Number.isFinite(rate)||rate<8000||rate>384000||!Number.isInteger(frames)||frames<1||frames>100000000||![1,2].includes(channels)||!/^[a-f0-9]{64}$/.test(identity))throw Error('Invalid analysis request');
if(fs.statSync(pcm).size!==frames*channels*4)throw Error('Incorrect planar PCM size');
const source=fs.readFileSync(path.join(__dirname,'analysis-worker.cjs'),'utf8');
// One acknowledged chunk in flight: do not copy the complete planar file into
// the adapter or accumulate a second track-sized message queue.
const worker=new Worker(`const {parentPort}=require('node:worker_threads');globalThis.self={postMessage:(x,t)=>parentPort.postMessage(x,t)};${source}\nparentPort.on('message',x=>{self.onmessage({data:x});if(x.t==='syzygy-chunk')parentPort.postMessage({t:'native-chunk-ready',serial:x.serial});});`,{eval:true});
const timeout=setTimeout(()=>{worker.terminate();process.exitCode=1;},175000);
worker.on('error',()=>{clearTimeout(timeout);process.exitCode=1;});
worker.on('message',async message=>{
 if(message.t==='syzygy-error'){clearTimeout(timeout);process.exitCode=1;await worker.terminate();return;}
 if(message.t!=='syzygy-result')return;
 clearTimeout(timeout);const r=message.result;
 // Only emit variable timing if the detector validated the whole beat map.
 const tempo=r.tempo?.variable&&!r.tempo.qualifiedGrid?null:r.tempo;
 fs.writeFileSync(destination,JSON.stringify({version:1,revision:6,identity,rate,frames,channels,
  bpm:tempo?.bpm??0,firstBeatSec:tempo?.firstBeatSec??0,confidence:tempo?.confidence??0,
  variable:!!tempo?.qualifiedGrid,beats:tempo?.qualifiedGrid?tempo.beats:[],
  key:r.key?.camelot??r.key?.name??'',threeBand:r.peaks?Buffer.from(r.peaks.threeBand).toString('base64'):''}),{flag:'wx'});
 await worker.terminate();
});
(async()=>{
 const file=fs.openSync(pcm,'r');let serial=0;
 try{
  worker.postMessage({t:'syzygy-begin',id:1,rate,length:frames,channels});
  for(let channel=0;channel<channels;channel++)for(let offset=0;offset<frames;offset+=65536){
   const count=Math.min(65536,frames-offset),raw=Buffer.alloc(count*4),samples=new Float32Array(count),sequence=++serial;
   if(fs.readSync(file,raw,0,raw.length,((channel*frames)+offset)*4)!==raw.length)throw Error('Truncated PCM input');
   for(let i=0;i<count;i++)samples[i]=raw.readFloatLE(i*4);
   const acknowledged=new Promise(resolve=>{const ready=x=>{if(x.t==='native-chunk-ready'&&x.serial===sequence){worker.off('message',ready);resolve();}};worker.on('message',ready);});
   worker.postMessage({t:'syzygy-chunk',id:1,serial:sequence,channel,offset,samples},[samples.buffer]);
   await acknowledged;
  }
  worker.postMessage({t:'syzygy-run',id:1,identity,wave:mode!=='timing-only',tempo:mode!=='wave-only',key:mode!=='wave-only'});
 }finally{fs.closeSync(file);}
})().catch(async()=>{clearTimeout(timeout);process.exitCode=1;await worker.terminate();});
