import {test} from 'node:test';
import assert from 'node:assert/strict';
import WebSocket from './vendor/ws/wrapper.mjs';
import {startPrivateService} from './server.mjs';
import {serviceOptions, PUBLIC_STUN} from './config.mjs';

const sleep=ms=>new Promise(r=>setTimeout(r,ms));
async function join(s,room,peer,extra={}) {
  const ws=new WebSocket(s.url.replace('http:','ws:')+'/signal');
  const messages=[]; ws.on('message',(raw,binary)=>messages.push(binary?raw:JSON.parse(raw)));
  await new Promise((r,j)=>{ws.once('open',r);ws.once('error',j);});
  ws.send(JSON.stringify({t:'join',v:21,room:room.room,pw:room.secret,creator:room.creator,peer,...extra}));
  if(extra.bulk)ws.send(JSON.stringify({t:'bulkping'}));
  for(let i=0;i<100;i++){if(messages.length)return {ws,messages,first:messages.shift()};await sleep(5);}
  throw Error('join timeout');
}
const create=async s=>(await fetch(s.url+'/v1/sessions',{method:'POST'})).json();

test('public configuration: bounded resources, optional external STUN, no TURN or weak metrics token',()=>{
  assert.equal(serviceOptions({}).maxPeers,2);
  assert.equal(serviceOptions({MAX_PEERS:'4'}).maxPeers,4);
  for(const value of ['1','5','2.5','NaN',''])assert.throws(()=>serviceOptions({MAX_PEERS:value}));
  assert.deepEqual(serviceOptions({}).ice,PUBLIC_STUN);
  assert.deepEqual(serviceOptions({ICE_SERVERS:'[]'}).ice,[]);
  for(const env of [{MAX_SOCKETS:'NaN'},{RECONNECT_GRACE_MS:'0'},{TRUST_PROXY:'yes'},{METRICS_TOKEN:'short'},{ICE_SERVERS:'[{"urls":"turn:host:3478"}]'}])
    assert.throws(()=>serviceOptions(env));
});

test('configured four-DJ rooms reject a fifth, preserve bulk/reconnect capacity and recover authority',async()=>{
  const s=await startPrivateService({...serviceOptions({MAX_PEERS:'4',PORT:'0'}),graceMs:25});
  try {
    const room=await create(s),members=[];
    for(const peer of ['fouraaaa','fourbbbb','fourcccc','fourdddd'])members.push(await join(s,room,peer));
    assert.equal(members[3].first.others.length,3);
    assert.equal(s.rooms.get(room.room).peers.size,4);
    const extra=await join(s,room,'foureeee');assert.equal(extra.first.reason,'full');
    const bulk=await join(s,room,'fourdddd',{bulk:true,pkey:members[3].first.pkey});
    assert.equal(bulk.first.t,'bulkpong');assert.equal(s.rooms.get(room.room).peers.size,4);
    const reconnect=await join(s,room,'fourdddd',{pkey:members[3].first.pkey});
    assert.equal(reconnect.first.t,'joined');assert.equal(reconnect.first.others.length,3);
    assert.equal(s.rooms.get(room.room).peers.size,4);
    members[0].ws.close();
    for(let i=0;i<100&&s.rooms.get(room.room).host!=='fourbbbb';i++)await sleep(5);
    assert.equal(s.rooms.get(room.room).host,'fourbbbb');
    const replacement=await join(s,room,'foureeee');assert.equal(replacement.first.t,'joined');
    assert.equal(replacement.first.hostId,'fourbbbb');assert.equal(replacement.first.others.length,3);
    assert.equal((await fetch(s.url+'/health')).status,200);
  } finally {await s.close();}
});

test('embedded room capacity is bounded to supported membership',async()=>{
  for(const maxPeers of [1,5,2.5,NaN])await assert.rejects(startPrivateService({maxPeers}),/maxPeers/);
});

test('public service requires protocol 21 even for its first member and bulk lane',async()=>{
  const s=await startPrivateService();
  try {
    const room=await create(s);
    const old=await join(s,room,'oldclient',{v:20});
    assert.deepEqual(old.first,{t:'refused',reason:'appupdate',requiredV:21});
    const h=await join(s,room,'newclient');assert.equal(h.first.hostV,21);
    const bulk=await join(s,room,'newclient',{bulk:true,pkey:h.first.pkey,v:20});
    assert.equal(bulk.first.reason,'appupdate');
    assert.equal((await (await fetch(s.url+'/health')).json()).sessionProtocol,21);
  } finally {await s.close();}
});

test('relay accounting and authenticated metrics; service outlives DJs and retains succession',async()=>{
  const key='a'.repeat(40),s=await startPrivateService({graceMs:25,metricsToken:key});
  try {
    const room=await create(s),h=await join(s,room,'hosttest'),g=await join(s,room,'guestest');
    const target=Buffer.from('guestest'),data=Buffer.alloc(1234,7);
    h.ws.send(Buffer.concat([Buffer.from([target.length]),target,data]));
    for(let i=0;i<100&&!g.messages.some(Buffer.isBuffer);i++)await sleep(5);
    assert(g.messages.some(Buffer.isBuffer));
    h.ws.send(JSON.stringify({t:'relay',to:'guestest',data:{t:'test',value:42}}));await sleep(15);
    assert.equal((await fetch(s.url+'/v1/metrics')).status,403);
    const response=await fetch(s.url+'/v1/metrics',{headers:{authorization:'Bearer '+key}}),m=await response.json();
    assert.equal(m.traffic.binaryRelayPayloadBytes,1234);assert(m.traffic.controlRelayBytes>0);
    assert(m.traffic.receivedBytes>1234&&m.traffic.sentBytes>1234);
    assert(!JSON.stringify(m).includes(room.secret));assert(!JSON.stringify(m).includes(room.room));
    h.ws.close();await sleep(80);assert.equal(s.rooms.get(room.room).host,'guestest');
    assert.equal((await fetch(s.url+'/health')).status,200);
    g.ws.close();await sleep(80);assert.equal((await fetch(s.url+'/health')).status,200);
    const another=await create(s);assert(another.room);
  } finally {await s.close();}
});

test('proxy rate identity cannot be spoofed directly; trusted proxy separates clients',async()=>{
  for(const trusted of [false,true]){
    const s=await startPrivateService({trustProxy:trusted,requestsPerMinute:2,maxRoomsPerIP:20});
    try {
      for(let n=0;n<2;n++)assert.equal((await fetch(s.url+'/v1/sessions',{method:'POST',headers:{'x-syzygy-client-ip':'192.0.2.1'}})).status,201);
      assert.equal((await fetch(s.url+'/v1/sessions',{method:'POST',headers:{'x-syzygy-client-ip':'192.0.2.2'}})).status,trusted?201:429);
    } finally {await s.close();}
  }
});

test('connection capacity is enforced and released on close',async()=>{
 const s=await startPrivateService({maxSocketsPerIP:1});
 try {
   const room=await create(s),h=await join(s,room,'socketone');
   const denied=new WebSocket(s.url.replace('http:','ws:')+'/signal');
   const error=await new Promise(r=>denied.once('error',r));assert.match(error.message,/403/);
   h.ws.close();await sleep(30);
   const reconnect=await join(s,room,'socketone',{pkey:h.first.pkey});assert.equal(reconnect.first.t,'joined');
 }finally {await s.close();}
});
