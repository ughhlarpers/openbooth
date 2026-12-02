import {test} from 'node:test';
import assert from 'node:assert/strict';
import WebSocket from './vendor/ws/wrapper.mjs';
import {startPrivateService} from './server.mjs';

const delay=ms=>new Promise(r=>setTimeout(r,ms));
async function client(service,join){
  const ws=new WebSocket(service.url.replace('http:','ws:')+'/signal');const messages=[];
  ws.on('message',(data,binary)=>messages.push(binary?Buffer.from(data):JSON.parse(data.toString())));
  await new Promise((r,j)=>{ws.once('open',r);ws.once('error',j);});ws.send(JSON.stringify({t:'join',v:21,...join}));
  const next=async predicate=>{for(let n=0;n<100;n++){const i=messages.findIndex(predicate);if(i>=0)return messages.splice(i,1)[0];await delay(5);}throw new Error('message timeout: '+JSON.stringify(messages));};
  return {ws,messages,next};
}
async function create(s){const r=await fetch(s.url+'/v1/sessions',{method:'POST'});assert.equal(r.status,201);return r.json();}
test('Independent sessions: authenticated capabilities, relay, bulk, isolation, reconnect and host migration',async()=>{
  const s=await startPrivateService({graceMs:40});
  try{
    const a=await create(s),b=await create(s);
    const check=await fetch(s.url+'/v1/check',{method:'POST',body:JSON.stringify(a)});assert.equal(check.status,404,'join must not create or steal an unclaimed room');
    const h=await client(s,{room:a.room,peer:'host1234',pw:a.secret,creator:a.creator,name:'Host'}),hj=await h.next(x=>x.t==='joined');assert.equal(hj.isHost,true);assert.equal(hj.demo,false);
    const denial=await client(s,{room:a.room,peer:'bad12345',pw:'x'.repeat(43)});assert.equal((await denial.next(x=>x.t==='refused')).reason,'pw');
    const unicode=await client(s,{room:a.room,peer:'bad12346',pw:'é'.repeat(43)});assert.equal((await unicode.next(x=>x.t==='refused')).reason,'pw');
    const g=await client(s,{room:a.room,peer:'guest123',pw:a.secret}),gj=await g.next(x=>x.t==='joined');assert.equal(gj.hostId,'host1234');assert.deepEqual(gj.others,['host1234']);await h.next(x=>x.t==='peer-join');
    const checked=await fetch(s.url+'/v1/check',{method:'POST',body:JSON.stringify({room:a.room,secret:a.secret})});assert.equal(checked.status,200);
    h.ws.send(JSON.stringify({t:'relay',to:'guest123',from:'forged',data:{t:'ping',t0:123}}));assert.equal((await g.next(x=>x.t==='relay')).from,'host1234');
    g.ws.send(JSON.stringify({t:'offer',to:'host1234',sdp:{type:'offer',sdp:'test'},up:1}));const offer=await h.next(x=>x.t==='offer');assert.equal(offer.from,'guest123');assert.equal(offer.up,1);
    const unauthorized=await client(s,{room:a.room,peer:'host1234',bulk:true,pkey:'forged'});assert.equal((await unauthorized.next(x=>x.t==='refused')).reason,'pw');
    const bulk=await client(s,{room:a.room,peer:'host1234',bulk:true,pkey:hj.pkey});await delay(10);bulk.ws.send(JSON.stringify({t:'bulkping'}));await bulk.next(x=>x.t==='bulkpong');
    const to=Buffer.from('guest123');bulk.ws.send(Buffer.concat([Buffer.from([to.length]),to,Buffer.from([0,1,255,4])]));const packet=await g.next(Buffer.isBuffer);assert.equal(packet.subarray(1,1+packet[0]).toString(),'host1234');assert.deepEqual([...packet.subarray(1+packet[0])],[0,1,255,4]);
    const other=await client(s,{room:b.room,peer:'other123',pw:b.secret,creator:b.creator});await other.next(x=>x.t==='joined');h.ws.send(JSON.stringify({t:'relay',to:'other123',data:{t:'secret'}}));await delay(25);assert.equal(other.messages.filter(x=>x.t==='relay').length,0);
    const steal=await client(s,{room:a.room,peer:'host1234',pw:a.secret,pkey:'wrong'});assert.equal((await steal.next(x=>x.t==='refused')).reason,'peer');
    const reconnect=await client(s,{room:a.room,peer:'host1234',pw:a.secret,pkey:hj.pkey});assert.equal((await reconnect.next(x=>x.t==='joined')).isHost,true);await h.next(x=>x.t==='displaced');await delay(60);assert.equal(s.rooms.get(a.room).peers.get('host1234').ws.readyState,1);
    reconnect.ws.close();assert.equal((await g.next(x=>x.t==='host')).peer,'guest123');assert.equal(s.rooms.get(a.room).host,'guest123');
    assert.equal((await fetch(s.url+'/rooms')).status,404,'no discovery');
    assert.equal((await fetch(s.url+'/v1/sessions',{method:'POST',headers:{Origin:'https://evil.example'}})).status,403);
  }finally{await s.close();}
});


test('Short room codes resolve only live rooms; own origin and two-member limit',async()=>{
 const s=await startPrivateService({ice:[],graceMs:40});
 try{
  const room=await create(s);assert.match(room.room,/^[A-Z2-9]{10}$/);
  const resolve=()=>fetch(s.url+'/v1/resolve',{method:'POST',headers:{Origin:'https://syzygy.local','content-type':'application/json'},body:JSON.stringify({code:room.room})});
  assert.equal((await resolve()).status,404);
  const h=await client(s,{room:room.room,peer:'hostcode',pw:room.secret,creator:room.creator});assert.deepEqual((await h.next(x=>x.t==='joined')).ice,[]);
  const response=await resolve();assert.equal(response.status,200);const found=await response.json();assert.equal(found.secret,room.secret);assert.equal(found.creator,undefined);
  const g=await client(s,{room:room.room,peer:'guestcod',pw:found.secret});await g.next(x=>x.t==='joined');
  const third=await client(s,{room:room.room,peer:'thirdcod',pw:found.secret});assert.equal((await third.next(x=>x.t==='refused')).reason,'full');
  assert.equal((await fetch(s.url+'/health',{headers:{Origin:'https://untrusted.example'}})).status,403);
 }finally{await s.close();}
});
