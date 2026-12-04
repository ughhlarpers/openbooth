import http from 'node:http';
import {randomBytes, timingSafeEqual} from 'node:crypto';
import {pathToFileURL} from 'node:url';
import {isIP} from 'node:net';
import {serviceOptions, SESSION_PROTOCOL} from './config.mjs';
import {WebSocketServer} from './vendor/ws/wrapper.mjs';

const token=()=>randomBytes(32).toString('base64url');
const equal=(a,b)=>{if(typeof a!=='string'||typeof b!=='string')return false;const x=Buffer.from(a),y=Buffer.from(b);return x.length===y.length&&timingSafeEqual(x,y);};
// Compatible with the pinned peer transport. No accounts, discovery, media
// storage, previews, analytics, or external application API requests. Compression stays disabled.
export async function startPrivateService({host='127.0.0.1',port=0,maxRooms=1000,maxPeers=2,idleMs=600000,graceMs=15000,ice=[],testNetwork=null,maxSockets=400,maxSocketsPerIP=16,requestsPerMinute=180,maxRateEntries=10000,maxRoomsPerIP=10,trustProxy=false,metricsToken='' }={}) {
  if(!Number.isInteger(maxPeers)||maxPeers<2||maxPeers>4)throw new Error('maxPeers must be an integer between 2 and 4');
  const started=Date.now(),connectionsByIP=new Map();
  const traffic={receivedBytes:0,sentBytes:0,binaryRelayPayloadBytes:0,binaryRelayPackets:0,controlRelayBytes:0};
  const clientIP=req=>{const forwarded=req.headers['x-syzygy-client-ip'];return trustProxy&&typeof forwarded==='string'&&isIP(forwarded)?forwarded:req.socket.remoteAddress;};
  const metrics=()=>({protocol:SESSION_PROTOCOL,uptimeSeconds:(Date.now()-started)/1000,rooms:rooms.size,connections:wss.clients.size,traffic:{...traffic},network:{...networkStats}});
  const networkStats={delayed:0,dropped:0,pending:0};let packetNumber=0;const rooms=new Map(),rates=new Map(); let stopping=false;
  const allowedOrigins=new Set(['https://syzygy.local']);
  function rate(ip,cost=1){const now=Date.now();let r=rates.get(ip);if(!r||now-r.at>60000){if(!r&&rates.size>=maxRateEntries)return false;rates.set(ip,r={at:now,n:0});}r.n+=cost;return r.n<=requestsPerMinute;}
  function send(ws,message,binary=false){if(!ws||ws.readyState!==1)return false;if(ws.bufferedAmount>8*1024*1024){ws.close(1013,'receiver overloaded');return false;}const payload=binary?message:JSON.stringify(message);const payloadBytes=Buffer.byteLength(payload);
    const deliver=()=>{traffic.sentBytes+=payloadBytes;ws.send(payload,{binary});};
    if(testNetwork&&(binary||message?.t==='relay')){
      packetNumber++;if(binary&&Number(testNetwork.dropEvery)>0&&packetNumber%Number(testNetwork.dropEvery)===0){networkStats.dropped++;return false;}
      const bytes=Buffer.byteLength(payload);if(networkStats.pending+bytes>8*1024*1024){ws.close(1013,'test queue overloaded');return false;}
      const base=Math.max(0,Math.min(250,Number(testNetwork.delayMs)||0)),jitter=Math.max(0,Math.min(100,Number(testNetwork.jitterMs)||0));
      const wait=Math.max(0,base+jitter*Math.sin(packetNumber*2.399963));networkStats.delayed++;networkStats.pending+=bytes;
      setTimeout(()=>{networkStats.pending-=bytes;if(ws.readyState===1&&ws.bufferedAmount<8*1024*1024)deliver();},wait);return true;
    }
    deliver();return true;}
  function broadcast(room,message,except){for(const p of room.peers.values())if(p.id!==except)send(p.ws,message);}
  function remove(room,p){if(room.peers.get(p.id)!==p)return;room.peers.delete(p.id);p.bulk?.terminate();broadcast(room,{t:'peer-leave',peer:p.id});if(room.host===p.id){room.host=[...room.peers.values()].find(x=>x.ws?.readyState===1)?.id??null;if(room.host)broadcast(room,{t:'host',peer:room.host});}room.last=Date.now();}
  async function read(req){let text='';for await(const chunk of req){text+=chunk;if(Buffer.byteLength(text)>8192)throw new Error('body too large');}return JSON.parse(text);}
  const server=http.createServer(async(req,res)=>{
    res.setHeader('cache-control','no-store');res.setHeader('content-type','application/json');res.setHeader('x-content-type-options','nosniff');
    const origin=req.headers.origin;
    if(origin&&!allowedOrigins.has(origin)){res.writeHead(403);res.end('{"error":"origin"}');return;}
    if(origin)res.setHeader('access-control-allow-origin',origin);
    res.setHeader('vary','Origin');
    if(req.method==='OPTIONS'){res.setHeader('access-control-allow-methods','POST, GET, OPTIONS');res.setHeader('access-control-allow-headers','content-type');res.writeHead(204);res.end();return;}
    if(req.url==='/health'&&req.method==='GET'){res.end(JSON.stringify({ok:true,protocol:'syzygy-private-2',sessionProtocol:SESSION_PROTOCOL}));return;}
    if(req.url==='/v1/metrics'&&req.method==='GET'){if(!metricsToken||!equal(req.headers.authorization,'Bearer '+metricsToken)){res.writeHead(403);res.end('{"error":"Forbidden"}');return;}res.end(JSON.stringify(metrics()));return;}
    if(!rate(clientIP(req))){res.writeHead(429);res.end('{"error":"Try again later"}');return;}
    try{
      if(req.url==='/v1/sessions'&&req.method==='POST'){
        if(rooms.size>=maxRooms||[...rooms.values()].filter(r=>r.createdIP===clientIP(req)).length>=maxRoomsPerIP){res.writeHead(503);res.end('{"error":"Service at capacity"}');return;}
        const alphabet='ABCDEFGHJKLMNPQRSTUVWXYZ23456789';
        const id=Array.from(randomBytes(10),b=>alphabet[b%32]).join(''),secret=token(),creator=token();
        rooms.set(id,{id,secret,creator,peers:new Map(),host:null,version:null,createdIP:clientIP(req),last:Date.now()});
        res.writeHead(201);res.end(JSON.stringify({room:id,secret,creator}));return;
      }
      if(req.url==='/v1/resolve'&&req.method==='POST'){
        const body=await read(req),code=String(body.code??'').trim().toUpperCase(),room=rooms.get(code);
        const found=/^[A-Z2-9]{10}$/.test(code)&&room&&room.peers.get(room.host)?.ws?.readyState===1;
        res.writeHead(found?200:404);res.end(JSON.stringify(found?{room:room.id,secret:room.secret}:{error:'Room unavailable or code incorrect'}));return;
      }
      if(req.url==='/v1/check'&&req.method==='POST'){
        const body=await read(req),room=rooms.get(body.room);
        const found=!!room&&equal(room.secret,body.secret)&&room.peers.get(room.host)?.ws?.readyState===1;
        res.writeHead(found?200:404);res.end(JSON.stringify(found?{ok:true}:{error:'Session unavailable or code incorrect'}));return;
      }
      res.writeHead(404);res.end('{"error":"Not found"}');
    }catch{if(!res.headersSent)res.writeHead(400);res.end('{"error":"Invalid request"}');}
  });
  server.requestTimeout=10000;server.headersTimeout=10000;server.keepAliveTimeout=5000;server.maxConnections=maxSockets+100;
  const wss=new WebSocketServer({noServer:true,maxPayload:4*1024*1024,perMessageDeflate:false});
  server.on('upgrade',(req,socket,head)=>{
    const ip=clientIP(req);
    if(wss.clients.size>=maxSockets||(connectionsByIP.get(ip)||0)>=maxSocketsPerIP||req.url?.split('?')[0]!=='/signal'||(req.headers.origin&&!allowedOrigins.has(req.headers.origin))||!rate(ip)){socket.end('HTTP/1.1 403 Forbidden\r\nConnection: close\r\n\r\n');return;}
    connectionsByIP.set(ip,(connectionsByIP.get(ip)||0)+1);
    socket.once('close',()=>{const n=(connectionsByIP.get(ip)||1)-1;if(n)connectionsByIP.set(ip,n);else connectionsByIP.delete(ip);});
    socket.setNoDelay(true);wss.handleUpgrade(req,socket,head,ws=>wss.emit('connection',ws,req));
  });
  wss.on('connection',ws=>{
    let member=null,room=null,isBulk=false,alive=true,windowAt=Date.now(),bytes=0,count=0;
    const timer=setTimeout(()=>{if(!member)ws.close(1008,'join required');},5000);timer.unref();
    ws.on('pong',()=>alive=true);ws.on('error',()=>{});
    ws.on('message',(raw,binary)=>{
      if(Date.now()-windowAt>=1000){windowAt=Date.now();bytes=0;count=0;}
      bytes+=raw.length;count++;traffic.receivedBytes+=raw.length;
      if(bytes>24*1024*1024||count>8000){ws.close(1008,'rate exceeded');return;}
      if(binary){
        if(!member||!room||raw.length<2)return;
        const length=raw[0];if(!length||length>16||raw.length<=1+length)return;
        const target=room.peers.get(raw.subarray(1,1+length).toString());if(!target||target===member)return;
        const from=Buffer.from(member.id),packet=Buffer.concat([Buffer.from([from.length]),from,raw.subarray(1+length)]);
        if(send(target.bulk?.readyState===1?target.bulk:target.ws,packet,true)){traffic.binaryRelayPayloadBytes+=raw.length-1-length;traffic.binaryRelayPackets++;}room.last=Date.now();return;
      }
      let msg;try{msg=JSON.parse(raw.toString());}catch{ws.close(1007,'invalid JSON');return;}
      if(!msg||typeof msg!=='object'||Array.isArray(msg))return;
      if(!member){
        if(msg.t!=='join'||!/^[A-Z0-9]{1,32}$/.test(msg.room)||!/^[a-z0-9]{4,16}$/.test(msg.peer)){ws.close(1008,'invalid join');return;}
        room=rooms.get(msg.room);const existing=room?.peers.get(msg.peer);
        const refuse=reason=>{send(ws,{t:'refused',reason});ws.close(1008,'join refused');};
        if(msg.v!==SESSION_PROTOCOL){send(ws,{t:'refused',reason:'appupdate',requiredV:SESSION_PROTOCOL});ws.close(1008,'protocol 21 required');return;}
        if(!room){refuse('ended');return;}
        if(msg.bulk){
          if(!existing||!equal(existing.key,msg.pkey)||existing.ws?.readyState!==1){refuse('pw');return;}
          member=existing;isBulk=true;member.bulk?.terminate();member.bulk=ws;clearTimeout(timer);return;
        }
        if(!equal(room.secret,msg.pw)){refuse('pw');return;}
        const owner=equal(room.creator,msg.creator);
        if(!room.host&&!owner){refuse('ended');return;}
        if(room.version!==null&&room.version!==msg.v){refuse('appupdate');return;}
        if(existing&&!equal(existing.key,msg.pkey)){refuse('peer');return;}
        if(!existing&&room.peers.size>=maxPeers){refuse('full');return;}
        if(existing){clearTimeout(existing.gone);send(existing.ws,{t:'displaced'});existing.ws?.close(1000,'reconnected');existing.bulk?.terminate();}
        member=existing??{id:msg.peer,key:token()};
        member.ws=ws;member.bulk=null;member.name=String(msg.name??'DJ').slice(0,32);member.boot=String(msg.boot??'').slice(0,32);member.gone=null;
        room.peers.set(member.id,member);if(!room.host)room.host=member.id;room.version??=msg.v;room.last=Date.now();clearTimeout(timer);
        const others=[...room.peers.values()].filter(p=>p!==member&&p.ws?.readyState===1);
        send(ws,{t:'joined',isHost:room.host===member.id,hostId:room.host,hostV:room.version,pkey:member.key,others:others.map(p=>p.id),names:Object.fromEntries(others.map(p=>[p.id,p.name])),boots:Object.fromEntries(others.map(p=>[p.id,p.boot])),ice,fanout:0,demo:false});
        broadcast(room,{t:'peer-join',peer:member.id,name:member.name,boot:member.boot,seat:1},member.id);return;
      }
      if(msg.t==='bulkping'){send(ws,{t:'bulkpong'});return;}
      if(isBulk)return;
      if(['relay','offer','answer','ice'].includes(msg.t)){
        const target=room.peers.get(msg.to);if(!target||target===member)return;
        const forwarded={t:msg.t,from:member.id};
        if(msg.t==='relay'){if(!msg.data||typeof msg.data!=='object'||Array.isArray(msg.data))return;forwarded.data=msg.data;}
        else if(msg.t==='ice')forwarded.candidate=msg.candidate;
        else forwarded.sdp=msg.sdp;
        if(msg.up===1)forwarded.up=1;
        if(send(target.ws,forwarded)&&msg.t==='relay')traffic.controlRelayBytes+=Buffer.byteLength(JSON.stringify(forwarded));room.last=Date.now();return;
      }
      if(msg.t==='makehost'&&room.host===member.id&&room.peers.get(msg.peer)?.ws?.readyState===1){room.host=msg.peer;broadcast(room,{t:'host',peer:room.host});}
      // Public-air/preview/diagnostic/social messages intentionally have no path.
    });
    ws.on('close',()=>{
      clearTimeout(timer);if(!member||!room||stopping)return;
      if(isBulk){if(member.bulk===ws)member.bulk=null;return;}
      if(member.ws!==ws)return;member.ws=null;member.bulk?.terminate();member.bulk=null;room.last=Date.now();
      member.gone=setTimeout(()=>remove(room,member),graceMs);member.gone.unref();
    });
    ws.checkAlive=()=>{if(!alive){ws.terminate();return;}alive=false;ws.ping();};
  });
  const sweep=setInterval(()=>{
    for(const ws of wss.clients)ws.checkAlive?.();
    const now=Date.now();for(const [id,room] of rooms)if(![...room.peers.values()].some(p=>p.ws?.readyState===1)&&now-room.last>idleMs){for(const p of room.peers.values())clearTimeout(p.gone);rooms.delete(id);}
    for(const [ip,r] of rates)if(now-r.at>60000)rates.delete(ip);
  },15000);sweep.unref();
  await new Promise((resolve,reject)=>{server.once('error',reject);server.listen(port,host,resolve);});
  return {server,rooms,networkStats,metrics,url:`http://${host.includes(':')?'['+host+']':host}:${server.address().port}`,async close(){stopping=true;clearInterval(sweep);for(const room of rooms.values())for(const p of room.peers.values())clearTimeout(p.gone);for(const ws of wss.clients)ws.terminate();await new Promise(resolve=>wss.close(resolve));await new Promise(resolve=>server.close(resolve));}};
}
if(process.argv[1]&&import.meta.url===pathToFileURL(process.argv[1]).href){
  const service=await startPrivateService(serviceOptions(process.env));
  console.log(`OpenBooth private signaling listening at ${service.url}`);
  for(const signal of ['SIGINT','SIGTERM'])process.on(signal,()=>service.close().then(()=>process.exit(0)));
}
