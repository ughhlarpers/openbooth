import {test} from 'node:test';
import assert from 'node:assert/strict';
import http from 'node:http';
import {existsSync} from 'node:fs';
import {startPrivateService} from '../../services/private/server.mjs';
import WebSocket,{WebSocketServer} from './vendor/ws/wrapper.mjs';
import {RoomClient,serviceOrigin} from './room-client.mjs';
const wait=async predicate=>{const end=Date.now()+7000;while(Date.now()<end){if(predicate())return;await new Promise(r=>setTimeout(r,10));}throw Error('Timed out');};
test('service URLs retain TLS and explicit origin boundaries',()=>{
  for(const s of ['https://rooms.example','http://127.0.0.1:9876','http://[::1]:9876','http://localhost:9876'])assert.ok(serviceOrigin(s));
  for(const s of ['http://example.com','https://u:p@example.com','https://example.com/path','https://example.com?q=x','https://example.com/#x','file:///test'])assert.throws(()=>serviceOrigin(s));
});
test('invalid start cleans up and reports a failed state without a request',async()=>{
  const events=[];const client=new RoomClient(e=>events.push(e));await client.start({service:'http://example.com',mode:'host'});assert.equal(client.phase,'failed');assert.equal(client.closed,true);assert.ok(events.some(e=>e.t==='error'));assert.equal(client.ws,null);client.stop(false);
});
test('cancelled startup cannot create a late room or revive connection state',async()=>{
  let health,created=0;const server=http.createServer((req,res)=>{if(req.url==='/health')health=res;else{created++;res.end('{}');}});await new Promise(r=>server.listen(0,'127.0.0.1',r));
  const events=[];const client=new RoomClient(e=>events.push(e));
  try{const pending=client.start({service:`http://127.0.0.1:${server.address().port}`,mode:'host'});await wait(()=>health);client.stop();health.end(JSON.stringify({sessionProtocol:21}));await pending;assert.equal(created,0);assert.equal(client.closed,true);assert.equal(events.at(-1).phase,'offline');assert.equal(client.ws,null);}
  finally{client.stop(false);server.closeAllConnections();await new Promise(r=>server.close(r));}
});
test('outgoing backpressure rejects excess packets without growing a queue',()=>{
  const client=new RoomClient(()=>{});const socket={readyState:WebSocket.OPEN,bufferedAmount:8*1024*1024,send(){throw Error('Unexpected send');}};
  assert.throws(()=>client.sendSocket(socket,{t:'probe'}),/queue is full/);assert.equal(client.sentBytes,0);
});

async function signalingFixture(onJoin){
  const server=http.createServer((req,res)=>{
    res.setHeader('content-type','application/json');
    res.end(JSON.stringify(req.url==='/health'?{sessionProtocol:21}:{room:'AAAAAAAAAA',secret:'local-test',creator:'local-test'}));
  });
  const sockets=new WebSocketServer({server,autoPong:false});
  sockets.on('connection',socket=>socket.once('message',raw=>{
    const join=JSON.parse(raw.toString());
    if(!join.bulk)onJoin(socket,join);
  }));
  await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));
  return {
    url:`http://127.0.0.1:${server.address().port}`,
    async close(){
      for(const socket of sockets.clients)socket.terminate();
      await new Promise(resolve=>sockets.close(resolve));
      server.closeAllConnections();
      await new Promise(resolve=>server.close(resolve));
    }
  };
}

test('an upgraded signal socket must acknowledge room membership',async()=>{
  let joins=0;
  const fixture=await signalingFixture(()=>++joins);
  const events=[];
  const client=new RoomClient(event=>events.push(event),{direct:false,signalJoinTimeoutMs:200});
  try{
    await client.start({service:fixture.url,mode:'host',peer:'aaaa'});
    await wait(()=>joins===1);
    await wait(()=>client.phase==='failed');
    assert.equal(client.closed,true);
    assert.ok(events.some(event=>event.t==='error'&&/acknowledge room membership/.test(event.message)));
    assert.equal(events.filter(event=>event.phase==='joined').length,0);
  }finally{client.stop(false);await fixture.close();}
});

test('a stalled signal pong triggers reconnect and a healthy idle link stays joined',async()=>{
  let signals=0,pongs=0;
  const joins=[];
  const fixture=await signalingFixture((socket,join)=>{
    const stalled=++signals===1;
    joins.push(join);
    socket.send(JSON.stringify({t:'joined',hostV:21,hostId:'aaaa',pkey:'reconnect-key',others:[]}));
    socket.on('ping',payload=>{
      if(stalled){
        socket.pong(Buffer.from('unmatched'));
        return;
      }
      ++pongs;
      socket.pong(payload);
    });
  });
  const events=[];
  const client=new RoomClient(event=>events.push(event),{
    direct:false,signalPingIntervalMs:100,signalPongTimeoutMs:200
  });
  try{
    await client.start({service:fixture.url,mode:'host',peer:'aaaa'});
    await wait(()=>signals===2&&client.phase==='joined'&&pongs>=3);
    assert.equal(events.filter(event=>event.phase==='reconnecting').length,1);
    assert.equal(client.room,'AAAAAAAAAA');
    assert.equal(joins[1].peer,joins[0].peer);
    assert.equal(joins[1].boot,joins[0].boot);
    assert.equal(joins[1].pkey,'reconnect-key');
    client.stop();
    const closed=events.length;
    await new Promise(resolve=>setTimeout(resolve,350));
    assert.equal(events.length,closed);
    assert.equal(client.phase,'offline');
  }finally{client.stop(false);await fixture.close();}
});
test('real isolated service: membership, authenticated payload/bulk, reconnect and succession',async()=>{
  // A staged relay-only build leaves direct enabled so this test covers the
  // missing native add-on fallback. A source checkout may contain the add-on.
  const fallback=!existsSync(new URL('./vendor/rtc',import.meta.url));
  const service=await startPrivateService({graceMs:1000});const events=[[],[],[]];const clients=events.map(list=>new RoomClient(e=>list.push(e),{direct:fallback}));const [a,b,c]=clients;
  try{
    await a.start({service:service.url,mode:'host',name:'Alice',peer:'aaaa'});await wait(()=>a.phase==='joined');const code=a.room;
    await b.start({service:service.url,mode:'join',code,name:'Bob',peer:'bbbb'});await wait(()=>b.phase==='joined'&&a.peers.has('bbbb'));
    if(fallback){
      await wait(()=>b.rtcPromise);
      await assert.rejects(b.rtcPromise,{code:'ERR_MODULE_NOT_FOUND'});
      assert.equal(b.directPath(),'relay');
    }
    assert.equal(b.peers.get('aaaa').name,'Alice');assert.equal(a.peers.get('bbbb').name,'Bob');assert.equal(b.host,'aaaa');
    const forwarded={t:'hand',peer:'original-author',seq:42,at:12345,value:.7};b.relay('aaaa',forwarded);await wait(()=>events[0].some(e=>e.t==='relay'));
    assert.deepEqual(events[0].find(e=>e.t==='relay'),{t:'relay',from:'bbbb',data:forwarded});
    const binary=Buffer.alloc(200003);for(let i=0;i<binary.length;i++)binary[i]=i%251;a.sendBinary('bbbb',binary);await wait(()=>events[1].some(e=>e.t==='binary'));assert.deepEqual(Buffer.from(events[1].find(e=>e.t==='binary').data,'base64'),binary);
    assert.throws(()=>a.relay('outsider',{t:'probe'}));
    const before=events[0].filter(e=>e.phase==='joined').length;
    a.reconnect();
    // A bridge command in the same input batch must see the connection as
    // unavailable before the WebSocket's asynchronous close event arrives.
    assert.equal(a.phase,'reconnecting');
    a.reconnect();
    await wait(()=>events[0].filter(e=>e.phase==='joined').length>before);
    assert.equal(events[0].filter(e=>e.phase==='reconnecting').length,1);
    assert.equal(a.host,'aaaa');
    a.handoff('bbbb');await wait(()=>a.host==='bbbb'&&b.host==='bbbb');a.stop();await wait(()=>!b.peers.has('aaaa'));assert.equal(b.host,'bbbb');
    await c.start({service:service.url,mode:'join',code,name:'Charlie',peer:'cccc'});await wait(()=>c.phase==='joined'&&b.peers.has('cccc'));assert.equal(c.host,'bbbb');
    b.relay('cccc',{t:'snapshot',peer:'bbbb',decks:[0,1,2,3]});await wait(()=>events[2].some(e=>e.t==='relay'));assert.equal(events[2].find(e=>e.t==='relay').data.t,'snapshot');
    b.stop();await wait(()=>c.host==='cccc');assert.equal(c.phase,'joined');assert.ok(service.metrics().traffic.binaryRelayPayloadBytes>=binary.length);
    assert.ok(events.flat().every(e=>!('secret'in e)&&!('pkey'in e)&&!('creator'in e)));
  }finally{for(const c of clients)c.stop(false);await service.close();}
});
test('incompatible and unauthorized joins are refused by actual service',async()=>{
  const service=await startPrivateService();const events=[];const a=new RoomClient(e=>events.push(e));
  async function refused(v,pw){return new Promise((resolve,reject)=>{const ws=new WebSocket(service.url.replace('http','ws')+'/signal');ws.on('error',reject);ws.on('open',()=>ws.send(JSON.stringify({t:'join',room:a.room,peer:'zzzz',v,pw})));ws.on('message',raw=>{const m=JSON.parse(raw);ws.close();resolve(m);});});}
  try{await a.start({service:service.url,mode:'host'});await wait(()=>a.phase==='joined');assert.deepEqual(await refused(20,'wrong'),{t:'refused',reason:'appupdate',requiredV:21});assert.equal((await refused(21,'wrong')).reason,'pw');
    const b=new RoomClient(e=>events.push(e));try{await b.start({service:service.url,mode:'join',code:'AAAAAAAAAA'});assert.equal(b.phase,'failed');assert.ok(events.some(e=>e.t==='error'&&/Room unavailable/.test(e.message)));}finally{b.stop(false);}
  }finally{a.stop(false);await service.close();}
});
