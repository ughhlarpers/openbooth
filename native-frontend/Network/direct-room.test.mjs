import {test} from 'node:test';
import assert from 'node:assert/strict';
import {RoomClient} from './room-client.mjs';
import {NativePeer} from './native-peer.mjs';
import {startPrivateService} from '../../services/private/server.mjs';
const wait=async check=>{const end=Date.now()+12000;while(!check()){if(Date.now()>end)throw Error('Direct room timeout');await new Promise(r=>setTimeout(r,10));}};
const config={iceServers:[]};
test('a buffered native binary send is accepted, while refusal and queue limits still allow fallback',()=>{
  const payload=Buffer.alloc(65536);
  let buffered=100,result=false,connected=true,open=true,calls=0;
  const channel={
    isOpen:()=>open,
    maxMessageSize:()=>payload.length,
    bufferedAmount:()=>buffered,
    // A successful queued send can drain in the time between JS calls.
    sendMessageBinary:()=>{++calls;return result;},
  };
  const peer={channels:new Map([[1,channel]]),closed:false,pc:{state:()=>connected?'connected':'disconnected'}};
  const send=(packet=payload)=>NativePeer.prototype.send.call(peer,1,packet);
  assert.equal(send(),true);
  connected=false;
  assert.equal(send(),false);
  connected=true;
  result=true;
  assert.equal(send(),true);
  buffered=4*1024*1024;
  assert.equal(send(),false);
  buffered=0;
  assert.equal(send(Buffer.alloc(payload.length+1)),false);
  open=false;
  assert.equal(send(),false);
  assert.equal(calls,3);
});
test('real service and native peers: direct payloads, in-flight replay, relay fallback, reconnect and succession',async()=>{
  const service=await startPrivateService({graceMs:1000});const events=[[],[]];
  const [a,b]=events.map(out=>new RoomClient(e=>out.push(e)));
  try{
    await a.start({...config,service:service.url,mode:'host',peer:'aaaa'});await wait(()=>a.phase==='joined');
    await b.start({...config,service:service.url,mode:'join',code:a.room,peer:'bbbb'});
    await wait(()=>a.directPath()==='direct'&&b.directPath()==='direct');
    for(const [client,role] of [[a,'offerer'],[b,'answerer']]){
      const {directSetup}=client.transportEvidence();
      assert.deepEqual(Object.keys(directSetup).sort(),['enabled','errorStage','libraryReady','links']);
      assert.equal(directSetup.enabled,true);
      assert.equal(directSetup.libraryReady,true);
      assert.equal(directSetup.errorStage,'');
      const [{helloSent,helloReceived,connection}]=directSetup.links;
      assert.ok(helloSent&&helloReceived);
      assert.equal(connection.role,role);
      assert.ok(connection.localDescription&&connection.remoteDescription);
      assert.ok(connection.localCandidates>0&&connection.remoteCandidates>0);
      assert.equal(connection.openChannels,2);
      assert.equal(connection.closeReason,'');
    }
    const before=service.metrics().traffic.controlRelayBytes;
    const original={t:'control',peer:'author',seq:17,at:1234,path:'ch0.fader',value:.7};
    a.relay('bbbb',original);const bytes=Buffer.alloc(200003,7);b.sendBinary('aaaa',bytes);
    await wait(()=>events[1].some(e=>e.t==='relay')&&events[0].some(e=>e.t==='binary'));
    assert.deepEqual(events[1].find(e=>e.t==='relay').data,original);
    assert.deepEqual(Buffer.from(events[0].find(e=>e.t==='binary').data,'base64'),bytes);
    assert.ok(b.transportEvidence().bulk.directBytes>=bytes.length);
    assert.equal(b.transportEvidence().bulk.relayBytes,0);
    assert.equal(service.metrics().traffic.controlRelayBytes,before,'musical control must bypass service');
    await wait(()=>[a,b].every(c=>[...c.directPeers.values()].every(r=>r.lanes.every(l=>l.pending.size===0))));
    const ar=a.directPeers.get('bbbb'),oldId=ar.lanes[0].identity.toString('hex');
    // Simulate a carrier accepting but losing packets immediately before failure.
    const saved=ar.pc.send.bind(ar.pc),lost=[];ar.pc.send=(index,p)=>{lost.push(Buffer.from(p));return true;};
    a.relay('bbbb',{t:'pause',seq:18});a.sendBinary('bbbb',Buffer.from('in-flight chunk'));ar.pc.send=saved;ar.pc.close();
    await wait(()=>events[1].some(e=>e.data?.seq===18)&&events[1].some(e=>e.t==='binary'));
    assert.equal(a.directPath(),'relay');
    assert.equal(a.transportEvidence().directSetup.links[0].connection.closeReason,'local-close');
    assert.ok(a.transportEvidence().bulk.relayBytes>0);
    for(const packet of lost)for(const lane of b.directPeers.get('aaaa').lanes)lane.receive(packet);
    assert.equal(events[1].filter(e=>e.data?.seq===18).length,1);
    b.relay('aaaa',{t:'after-fallback',seq:19});await wait(()=>events[0].some(e=>e.data?.seq===19));
    const replayBytes=a.transportEvidence().bulk.relayBytes;
    a.reconnect();await wait(()=>a.phase==='reconnecting');await wait(()=>a.phase==='joined'&&a.directPath()==='direct'&&b.directPath()==='direct');
    assert.ok(a.transportEvidence().bulk.relayBytes>=replayBytes);
    assert.notEqual(a.directPeers.get('bbbb').lanes[0].identity.toString('hex'),oldId,'reconnect gets a fresh carrier generation');
    a.handoff('bbbb');await wait(()=>a.host==='bbbb'&&b.host==='bbbb');
    a.stop();await wait(()=>!b.peers.has('aaaa'));assert.equal(b.directPeers.size,0);assert.equal(b.host,'bbbb');
    assert.ok(events.flat().every(e=>!('secret'in e)&&!('pkey'in e)));
  }finally{a.stop(false);b.stop(false);await service.close();}
});
test('missing native library and relay-only peer remain usable',async()=>{
  const service=await startPrivateService();const events=[],hostEvents=[];
  const a=new RoomClient(e=>hostEvents.push(e),{rtcLoader:async()=>{throw Error('Private installation path');}}),b=new RoomClient(e=>events.push(e),{direct:false});
  try{
    await a.start({...config,service:service.url,mode:'host',peer:'aaaa'});await wait(()=>a.phase==='joined');
    await b.start({...config,service:service.url,mode:'join',code:a.room,peer:'bbbb'});await wait(()=>b.phase==='joined'&&a.peers.has('bbbb'));
    a.relay('bbbb',{t:'still-works'});await wait(()=>events.some(e=>e.data?.t==='still-works'));assert.equal(a.directPath(),'relay');
    const bytes=Buffer.from('relayed track bytes');
    a.sendBinary('bbbb',bytes);await wait(()=>events.some(e=>e.t==='binary'));
    assert.deepEqual(a.transportEvidence().bulk,{directBytes:0,relayBytes:bytes.length});
    assert.deepEqual(a.transportEvidence().directSetup,{enabled:true,libraryReady:false,errorStage:'load-native-library',links:[{helloSent:false,helloReceived:false,connection:null}]});
    assert.deepEqual(hostEvents.filter(e=>e.t==='state').at(-1).directSetup,a.transportEvidence().directSetup);
    a.stop();
    assert.equal(hostEvents.at(-1).directSetup,null);
  }finally{a.stop(false);b.stop(false);await service.close();}
});
test('native-capable client does not start a connection for a relay-only peer',async()=>{
  const service=await startPrivateService();const events=[];
  const a=new RoomClient(()=>{}),b=new RoomClient(e=>events.push(e),{direct:false});
  try{
    await a.start({...config,service:service.url,mode:'host',peer:'aaaa'});await wait(()=>a.phase==='joined');assert.equal(a.rtcPromise,undefined);
    await b.start({...config,service:service.url,mode:'join',code:a.room,peer:'bbbb'});await wait(()=>a.directPeers.get('bbbb')?.announced);
    assert.equal(a.directPeers.get('bbbb').pc,undefined);assert.equal(a.directPeers.get('bbbb').lanes,undefined);
    a.relay('bbbb',{t:'legacy-carrier'});await wait(()=>events.some(e=>e.data?.t==='legacy-carrier'));
  }finally{a.stop(false);b.stop(false);await service.close();}
});

test('rejoining guest can receive an offer before its direct peer is ready',async()=>{
  const service=await startPrivateService();
  const a=new RoomClient(()=>{}),b=new RoomClient(()=>{});
  let resume;
  const pause=new Promise(resolve=>{resume=resolve;});
  const waitDirect=async stage=>{
    try{
      await wait(()=>a.directPath()==='direct'&&b.directPath()==='direct');
    }catch(error){
      const routes=[a,b].map(client=>({phase:client.phase,...client.transportEvidence()}));
      assert.fail(`${error.message} at ${stage}: ${JSON.stringify(routes)}`);
    }
  };
  try{
    await a.start({...config,service:service.url,mode:'host',peer:'aaaa'});
    await wait(()=>a.phase==='joined');
    await b.start({...config,service:service.url,mode:'join',code:a.room,peer:'bbbb'});
    await waitDirect('initial direct setup');
    const oldConnection=b.directPeers.get('aaaa').pc.id;
    const library=b.rtcPromise;
    let guestAnnounced=false,arrival=false,sendHeldHello;
    const sendAsHost=a.sendSocket.bind(a),sendAsGuest=b.sendSocket.bind(b);
    const isHello=data=>data?.t==='relay'&&data.data?.t==='syzygy-direct-hello';
    a.sendSocket=(ws,data,binary)=>{
      // Let the guest announce its new generation before delivering the host's hello.
      if(isHello(data)&&!guestAnnounced){sendHeldHello=()=>sendAsHost(ws,data,binary);return;}
      return sendAsHost(ws,data,binary);
    };
    b.sendSocket=(ws,data,binary)=>{
      const result=sendAsGuest(ws,data,binary);
      if(isHello(data)&&!guestAnnounced){
        guestAnnounced=true;
        // The signaling socket can deliver messages while direct setup is pending.
        b.rtcPromise=pause.then(()=>library);
        sendHeldHello?.();
      }
      return result;
    };
    const socket=b.socket.bind(b);
    b.socket=()=>{
      const ws=socket();
      ws.on('message',(raw,binary)=>{
        if(!binary){const m=JSON.parse(raw.toString());if(m.t==='offer'&&m.from==='aaaa')arrival=true;}
      });
      return ws;
    };
    b.reconnect();
    await wait(()=>arrival);
    assert.equal(b.directPeers.get('aaaa')?.pc,undefined,'offer arrived before setup');
    assert.equal(b.directPeers.get('aaaa')?.earlyDescription?.type,'offer','early offer retained for this generation');
    resume();
    await waitDirect('reconnect after retained offer');
    assert.notEqual(b.directPeers.get('aaaa').pc.id,oldConnection);
  }finally{resume();a.stop(false);b.stop(false);await service.close();}
});

async function firstHelloScenario(dropFirst){
  const service=await startPrivateService({graceMs:1000});
  const events=[[],[]];
  const a=new RoomClient(e=>events[0].push(e)),b=new RoomClient(e=>events[1].push(e));
  const hellos=[];const relay={};let dropped=false;
  const install=(client,from)=>{
    const original=client.sendSocket.bind(client);
    client.sendSocket=(ws,data,binary)=>{
      if(!binary&&data?.t==='relay'&&data.data?.t==='syzygy-direct-hello'){
        const record={from,to:data.to,type:'syzygy-direct-hello',delivered:true};
        hellos.push(record);
        if(dropFirst&&!dropped&&from==='aaaa'&&data.to==='bbbb'){
          dropped=true;record.delivered=false;
          relay.pathAtSend={aaaa:a.directPath(),bbbb:b.directPath()};
          relay.bulkBefore=b.transportEvidence().bulk.relayBytes;
          try{
            b.relay('aaaa',{t:'relay-after-dropped-hello',seq:9});
            b.sendBinary('aaaa',Buffer.from('relay-after-dropped-hello-binary'));
            relay.probeSent=true;
          }catch(error){relay.probeError=String(error);}
          return;
        }
      }
      return original(ws,data,binary);
    };
  };
  install(a,'aaaa');install(b,'bbbb');
  try{
    await a.start({...config,service:service.url,mode:'host',peer:'aaaa'});
    await wait(()=>a.phase==='joined');
    await b.start({...config,service:service.url,mode:'join',code:a.room,peer:'bbbb'});
    await wait(()=>b.phase==='joined'&&a.peers.has('bbbb'));
    if(dropFirst){
      await wait(()=>hellos.length>=1);
      await wait(()=>events[0].some(e=>e.data?.t==='relay-after-dropped-hello')&&events[0].some(e=>e.t==='binary'));
      relay.controlRelayed=events[0].some(e=>e.data?.t==='relay-after-dropped-hello');
      relay.binaryRelayed=events[0].some(e=>e.t==='binary');
      relay.bulkAfter=b.transportEvidence().bulk;
      await wait(()=>{
        const link=a.transportEvidence().directSetup.links[0];
        return (a.directPath()==='direct'&&b.directPath()==='direct')||link?.connection?.closeReason;
      });
      relay.pathAfterWait={aaaa:a.directPath(),bbbb:b.directPath()};
    }else{
      await wait(()=>a.directPath()==='direct'&&b.directPath()==='direct');
    }
    const setup={aaaa:a.transportEvidence().directSetup,bbbb:b.transportEvidence().directSetup};
    return {dropFirst,hellos,paths:{aaaa:a.directPath(),bbbb:b.directPath()},setup,
      bulk:{aaaa:a.transportEvidence().bulk,bbbb:b.transportEvidence().bulk},relay,
      laterHelloCounts:{aaaa:hellos.filter(h=>h.from==='aaaa').length,
                        bbbb:hellos.filter(h=>h.from==='bbbb').length},
      recovered:a.directPath()==='direct'&&b.directPath()==='direct'};
  }finally{a.stop(false);b.stop(false);await service.close();}
}

test('first direct hello drop in one direction: observe retry, recovery and relay',async()=>{
  const control=await firstHelloScenario(false);
  const dropped=await firstHelloScenario(true);
  const aLink=dropped.setup.aaaa.links[0],bLink=dropped.setup.bbbb.links[0];
  const asymmetric=aLink.helloReceived!==bLink.helloReceived||
    (aLink.connection?.openChannels??0)!==(bLink.connection?.openChannels??0);
  console.log('FIRST-HELLO-EVIDENCE '+JSON.stringify({control,dropped,asymmetric},null,2));
  assert.equal(control.paths.aaaa,'direct');
  assert.equal(control.paths.bbbb,'direct');
  assert.ok(control.hellos.length>=2);
  assert.ok(control.hellos.every(h=>h.delivered));
  assert.ok(dropped.hellos.some(h=>!h.delivered));
  assert.equal(dropped.relay.pathAtSend.aaaa,'relay');
  assert.equal(dropped.relay.pathAtSend.bbbb,'relay');
  assert.equal(dropped.relay.controlRelayed,true);
  assert.equal(dropped.relay.binaryRelayed,true);
  assert.ok(dropped.relay.bulkAfter.relayBytes>dropped.relay.bulkBefore);
  assert.equal(dropped.recovered,true);
  assert.equal(dropped.paths.aaaa,'direct');
  assert.equal(dropped.paths.bbbb,'direct');
});
