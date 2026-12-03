// Isolated fixture check: prove one direct-signal pair is withheld and others pass.
import http from 'node:http';
import {once} from 'node:events';
import {WebSocket, WebSocketServer} from '../../services/private/vendor/ws/wrapper.mjs';
import {startPrivateService} from '../../services/private/server.mjs';
import {startFaultProxy, pairMatches, shouldWithhold} from './room-fault-service.mjs';

const upstream = http.createServer();
const upstreamWs = new WebSocketServer({noServer: true});
const seen = [];
upstream.on('upgrade', (request, socket, head) => {
  upstreamWs.handleUpgrade(request, socket, head, client => upstreamWs.emit('connection', client));
});
let connectionNo = 0;
upstreamWs.on('connection', client => {
  const connection = connectionNo++;
  client.on('message', (raw, binary) => {
    if (!binary) seen.push({connection, ...JSON.parse(raw.toString())});
  });
});
upstream.listen(0, '127.0.0.1');
await once(upstream, 'listening');
const upstreamUrl = `http://127.0.0.1:${upstream.address().port}`;
const pair = ['bbbb', 'eeee'];
const proxy = await startFaultProxy(upstreamUrl, pair);
const signal = proxy.url.replace(/^http/, 'ws') + '/signal';

function connect() {
  return new Promise((resolve, reject) => {
    const socket = new WebSocket(signal);
    socket.once('open', () => resolve(socket));
    socket.once('error', reject);
  });
}
const b = await connect();
const e = await connect();
b.send(JSON.stringify({t: 'join', peer: 'bbbb'}));
e.send(JSON.stringify({t: 'join', peer: 'eeee'}));
b.send(JSON.stringify({t: 'relay', to: 'eeee', data: {t: 'syzygy-direct-hello'}}));
e.send(JSON.stringify({t: 'relay', to: 'bbbb', data: {t: 'syzygy-direct-hello'}}));
b.send(JSON.stringify({t: 'offer', to: 'eeee', sdp: 'withheld-offer'}));
b.send(JSON.stringify({t: 'relay', to: 'eeee', data: {t: 'shared-control'}}));
b.send(JSON.stringify({t: 'relay', to: 'cccc', data: {t: 'syzygy-direct-hello'}}));
await new Promise(resolve => setTimeout(resolve, 300));

const fromB = seen.filter(row => row.connection === 0);
const fromE = seen.filter(row => row.connection === 1);
const bDirect = fromB.some(row => row.t === 'offer' ||
  (row.t === 'relay' && row.data?.t === 'syzygy-direct-hello' && row.to === 'eeee'));
const eDirect = fromE.some(row => row.t === 'relay' &&
  row.data?.t === 'syzygy-direct-hello' && row.to === 'bbbb');
const controlPassed = fromB.some(row => row.t === 'relay' &&
  row.data?.t === 'shared-control' && row.to === 'eeee');
const otherPairPassed = fromB.some(row => row.t === 'relay' &&
  row.data?.t === 'syzygy-direct-hello' && row.to === 'cccc');

if (!pairMatches('bbbb', 'eeee', pair) || !shouldWithhold({t: 'offer', to: 'eeee'}, 'bbbb', pair)) {
  throw new Error('pair matching failed');
}
if (bDirect || eDirect) throw new Error('withheld direct signal reached upstream');
if (!controlPassed) throw new Error('non-direct relay was dropped');
if (!otherPairPassed) throw new Error('unrelated direct signal was dropped');
console.log(JSON.stringify({status: 'PASS', withheldPair: pair, upstreamSeen: seen.length,
                            withheldDirectReachedUpstream: {bbbb: bDirect, eeee: eDirect},
                            controlPassed, otherPairPassed}, null, 2));
b.close();
e.close();
await proxy.close();
for (const client of upstreamWs.clients) client.terminate();
await new Promise(resolve => upstreamWs.close(resolve));
await new Promise(resolve => upstream.close(resolve));

const real = await startPrivateService({maxPeers: 4, graceMs: 1000});
const realProxy = await startFaultProxy(real.url, pair);
const health = await (await fetch(realProxy.url + '/health')).json();
const session = await (await fetch(realProxy.url + '/v1/sessions', {
  method: 'POST', headers: {'content-type': 'application/json'}, body: '{}'
})).json();
if (health.sessionProtocol !== 21) throw new Error('HTTP proxy health failed');
if (!/^[A-Z2-9]{10}$/.test(session.room) || !session.secret) throw new Error('HTTP proxy session failed');
console.log(JSON.stringify({status: 'PASS', httpProxyHealth: true, httpProxySession: true}, null, 2));
await realProxy.close();
await real.close();
