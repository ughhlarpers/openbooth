import {TrackTransfers} from '../Network/track-transfers.mjs';
import * as fs from 'node:fs/promises';import path from 'node:path';
const out=path.resolve(process.argv[2]);await fs.mkdir(out,{recursive:true});const cases=[];
const packet=(id,offset,bytes)=>{const p=Buffer.alloc(20+bytes.length);p.write('SYT1');Buffer.from(id,'hex').copy(p,4);p.writeBigUInt64BE(BigInt(offset),12);bytes.copy(p,20);return p;};
const wait=async f=>{const end=performance.now()+2000;while(!f()){if(performance.now()>end)throw Error('Guard did not finish');await new Promise(r=>setTimeout(r,5));}};
try{
 for(const name of ['outsideWindow','overlap','conflictingDuplicate','packetLimit']){
  const errors=[];const t=await TrackTransfers.create({root:path.join(out,name),sendControl:()=>{},sendBinary:()=>{},emit:e=>{if(e.t==='track-error')errors.push(e);}});
  try{t.membership('joined',['aaaa']);const manifest={identity:'a'.repeat(64),analysisHash:'b'.repeat(64),size:1000000,analysisSize:1000,extension:'.wav'};t.message('aaaa',{t:'track-offer',v:1,...manifest});t.request({peer:'aaaa',...manifest});await wait(()=>t.receiving.size===2);const s=[...t.receiving.values()].find(v=>v.kind==='audio');const send=(offset,bytes)=>t.binary('aaaa',packet(s.id,offset,bytes));
   if(name==='outsideWindow')send(4*65536,Buffer.alloc(1));
   if(name==='overlap'){send(65536,Buffer.alloc(100));send(65540,Buffer.alloc(100));}
   if(name==='conflictingDuplicate'){send(65536,Buffer.alloc(100));send(65536,Buffer.alloc(100,1));}
   if(name==='packetLimit')for(let n=0;n<65;++n)send(1+n,Buffer.alloc(1));
   await wait(()=>errors.length===1);if(t.receiving.size||t.downloads.size)throw Error(name+' retained rejected state');cases.push(name);
  }finally{await t.close();}
 }
 const result={status:'PASS',cases,scope:'Malformed transfer packets in isolated helpers, bounded memory and cleanup; no network/audio devices'};await fs.writeFile(path.join(out,'result.json'),JSON.stringify(result,null,2));console.log(JSON.stringify(result));
}catch(e){await fs.writeFile(path.join(out,'result.json'),JSON.stringify({status:'FAIL',error:e.message,cases},null,2));throw e;}
