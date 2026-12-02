// IPC test double only. Never launches Rust or opens an audio device.
const fs=require('node:fs'),crypto=require('node:crypto');
const output=process.argv[2],messages=[],patches=[];let input=Buffer.alloc(0),pending=null,waiting=false;
const send=o=>process.stdout.write(JSON.stringify(o)+'\n');
// Explicit shared-app recovery fixture. No DSP or scheduler acceptance claim.
const clocked=process.argv[4]==='clocked',origin=process.hrtime.bigint();
const now=()=>Number(process.hrtime.bigint())+1000000000;
const decks=Array.from({length:4},(_,deck)=>({deck,id:0,pos:0,playing:false,rate:1,at:now()}));
const position=d=>d.pos+(d.playing?(now()-d.at)*1e-9*d.rate:0);
if(clocked)setInterval(()=>send({t:'pos',host_ns:now(),frame:Number(process.hrtime.bigint()-origin)*48000/1e9,decks:decks.map(d=>({deck:d.deck,id:d.id,pos:position(d),playing:d.playing}))}),20);
send({t:'hello',device:'SIMULATED - NO AUDIO DEVICE',rate:48000,channels:Number(process.argv[3]||2)});
send({t:'tap',frames:3});process.stdout.write(Buffer.alloc(48,10));
function consume(){if(waiting)return;for(;;){
 if(pending){if(input.length<pending.bytes)return;const bytes=input.subarray(0,pending.bytes);
  patches.push({...pending.header,sha256:crypto.createHash('sha256').update(bytes).digest('hex'),left1:bytes.readFloatLE(4),right1:pending.header.channels>1?bytes.readFloatLE(pending.header.frames*4+4):null});input=input.subarray(pending.bytes);pending=null;waiting=true;process.stdin.pause();setTimeout(()=>{waiting=false;consume();process.stdin.resume();},5);return;}
 const at=input.indexOf(10);if(at<0)return;const m=JSON.parse(input.subarray(0,at));input=input.subarray(at+1);messages.push(m);
 if(m.t==='patch'){pending={header:m,bytes:m.frames*m.channels*4};continue;}
 if(m.t==='time')send({t:'time',id:m.id,host_ns:Number(process.hrtime.bigint())+1000000000});
 if(m.t==='test-stall-input'){
  // Acknowledge before leaving an owned pipe blocked until parent shutdown.
  // This test double is terminated by its own supervising parent/job only.
  waiting=true;process.stdin.pause();send({t:'pos',host_ns:Number(process.hrtime.bigint())+1000000000,frame:0,decks:[]});if(m.resumeMs>0&&m.resumeMs<=2000)setTimeout(()=>{waiting=false;consume();process.stdin.resume();},m.resumeMs);return;
 }
 if(clocked&&m.t==='alloc')Object.assign(decks[m.deck],{id:m.id,pos:0,playing:false,at:now()});
 if(clocked&&m.t==='unload')Object.assign(decks[m.deck],{id:0,pos:0,playing:false,at:now()});
 if(m.t==='transport'){if(clocked)Object.assign(decks[m.deck],{pos:m.pos,playing:m.playing,rate:m.rate,at:now()});else send({t:'pos',host_ns:Number(process.hrtime.bigint())+1000000000,decks:[{deck:m.deck,pos:m.pos,playing:m.playing}]});}
 if(m.t==='test-truncated-tap'){
  // Four complete programme frames plus five bytes of the next. Simulate
  // unexpected child EOF mid-packet; never opens an audio device.
  const bytes=Buffer.alloc(69);for(let i=0;i<4;i++){bytes.writeFloatLE(.125,i*16);bytes.writeFloatLE(-.25,i*16+4);}
  send({t:'tap',frames:1000});process.stdout.write(bytes,()=>process.exit(1));return;
 }
 if(m.t==='test-chunked-tap'){const bytes=Buffer.alloc(1000*16);for(let i=0;i<1000;i++){bytes.writeFloatLE(.1*i/1000,i*16);bytes.writeFloatLE(-.2*i/1000,i*16+4);bytes.writeFloatLE(10+i,i*16+8);bytes.writeFloatLE(-10-i,i*16+12);}if(clocked){/* Keep periodic position JSON outside this binary frame. */process.stdout.write(Buffer.concat([Buffer.from(JSON.stringify({t:'tap',frames:1000})+'\n'),bytes]));}else {send({t:'tap',frames:1000});process.stdout.write(bytes.subarray(0,5));setTimeout(()=>process.stdout.write(bytes.subarray(5)),250);}}
 if(m.t==='test-engine-health'){
  for(const event of [{deck:0,r:'studio',on:true,rate:1.2},{deck:0,r:'studio',on:false,rate:1},{deck:0,r:'starved',ms:12},{deck:1,r:'starved',ms:6},{deck:2,r:'lost',ms:3},{deck:0,r:'studiostep',ms:-4},{deck:99,r:'lost',ms:999},{deck:0,r:'starved',ms:'999'},{deck:1.5,r:'lost',ms:999},{deck:0,r:'lost',ms:-1},{deck:0,r:'studio',on:1,rate:1.2}])send({t:'deck',...event});
  for(let i=0;i<2000;i++)send({t:'deck',deck:0,r:'bend',k:0});
  send({t:'deck',deck:3,r:'studio',on:true,rate:1});
 }
 if(m.t==='quit'){fs.writeFileSync(output,JSON.stringify({simulation:true,audioDeviceOpened:false,messages,patches}));process.exit(0);}
}}
process.stdin.on('data',chunk=>{input=Buffer.concat([input,chunk]);consume();});
