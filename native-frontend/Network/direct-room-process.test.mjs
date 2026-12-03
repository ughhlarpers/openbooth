import assert from 'node:assert/strict';
import {fork} from 'node:child_process';
import {once} from 'node:events';
import {test} from 'node:test';
import {setTimeout as delay} from 'node:timers/promises';
import {fileURLToPath} from 'node:url';
import {RoomClient} from './room-client.mjs';
import {startPrivateService} from '../../services/private/server.mjs';

const isHello = packet => packet?.t === 'relay' && packet.data?.t === 'syzygy-direct-hello';
const status = client => ({phase: client.phase, ...client.transportEvidence()});
const config = {iceServers: []};

if (process.argv[2] === 'guest-fixture') {
  let sawHostControl = false;
  const client = new RoomClient(event => { if (event.data?.t === 'host-after-reconnect') sawHostControl = true; });
  let arrived = false;
  let release;
  process.on('message', async ({id, command, arg}) => {
    try {
      let result;
      if (command === 'join') await client.start({...config, ...arg, mode: 'join', peer: 'bbbb'});
      if (command === 'status') {
        const peer = client.directPeers.get('aaaa');
        result = {...status(client), arrived, hasEarlyOffer: peer?.earlyDescription?.type === 'offer',
                  hasNativePeer: !!peer?.pc, connectionId: peer?.pc?.id, sawHostControl};
      }
      if (command === 'reconnect') {
        const library = client.rtcPromise;
        const held = new Promise(resolve => { release = resolve; });
        const send = client.sendSocket.bind(client);
        const socket = client.socket.bind(client);
        client.sendSocket = (ws, data, binary) => {
          send(ws, data, binary);
          if (isHello(data)) {
            client.sendSocket = send;
            client.rtcPromise = held.then(() => library);
          }
        };
        client.socket = () => {
          const ws = socket();
          ws.on('message', (raw, binary) => {
            if (!binary && JSON.parse(raw.toString()).t === 'offer') arrived = true;
          });
          return ws;
        };
        client.reconnect();
      }
      if (command === 'release') release();
      if (command === 'send') client.relay('aaaa', {t: 'guest-after-reconnect'});
      if (command === 'stop') { release?.(); client.stop(false); }
      process.send({id, result}, () => { if (command === 'stop') process.disconnect(); });
    } catch (error) {
      process.send({id, error: String(error)});
    }
  });
} else {
  test('direct reconnect retains an early offer across separate helper processes', async () => {
    const service = await startPrivateService();
    const guest = fork(fileURLToPath(import.meta.url), ['guest-fixture'], {
      stdio: ['ignore', 'ignore', 'inherit', 'ipc'], windowsHide: true
    });
    const exited = once(guest, 'exit');
    let sawGuestControl = false;
    const host = new RoomClient(event => { if (event.data?.t === 'guest-after-reconnect') sawGuestControl = true; });
    let sequence = 0;
    function request(command, arg) {
      const id = ++sequence;
      return new Promise((resolve, reject) => {
        const onReply = reply => {
          if (reply.id !== id) return;
          finish(reply.error ? Error(reply.error) : null, reply.result);
        };
        const finish = (error, value) => {
          clearTimeout(timer);
          guest.off('message', onReply);
          if (error) reject(error);
          else resolve(value);
        };
        const timer = setTimeout(() => finish(Error(`Guest request timed out: ${command}`)), 3500);
        guest.on('message', onReply);
        guest.send({id, command, arg}, error => { if (error) finish(error); });
      });
    }

    async function waitFor(read, ready, stage) {
      const deadline = performance.now() + 12000;
      do {
        const result = await read();
        if (ready(result)) return result;
        await delay(10);
      } while (performance.now() < deadline);
      assert.fail(`${stage}: ${JSON.stringify({host: status(host), guest: await request('status')})}`);
    }
    const waitDirect = stage => waitFor(() => request('status'),
      guestStatus => host.directPath() === 'direct' && guestStatus.path === 'direct', stage);

    try {
      await host.start({...config, service: service.url, mode: 'host', peer: 'aaaa'});
      await waitFor(() => host.phase, phase => phase === 'joined', 'Host room entry');
      await request('join', {service: service.url, code: host.room});
      const initial = await waitDirect('Initial direct link');

      // Let the reconnecting guest advertise its new generation before it can
      // receive our hello. It will buffer the resulting offer while paused.
      const send = host.sendSocket.bind(host);
      let heldHello;
      host.sendSocket = (ws, data, binary) => {
        if (isHello(data)) heldHello = () => send(ws, data, binary);
        else send(ws, data, binary);
      };
      const acceptHello = (raw, binary) => {
        if (binary) return;
        const packet = JSON.parse(raw.toString());
        if (!isHello(packet) || packet.from !== 'bbbb') return;
        host.ws.off('message', acceptHello);
        host.sendSocket = send;
        heldHello?.();
      };
      host.ws.on('message', acceptHello);
      await request('reconnect');
      const paused = await waitFor(() => request('status'), report => report.arrived, 'Guest received early offer');
      assert.equal(paused.hasNativePeer, false);
      assert.equal(paused.hasEarlyOffer, true);
      await request('release');
      const recovered = await waitDirect('Direct recovery after early offer');
      assert.notEqual(recovered.connectionId, initial.connectionId);
      host.relay('bbbb', {t: 'host-after-reconnect'});
      await request('send');
      await waitFor(() => request('status'), report => report.sawHostControl && sawGuestControl, 'Two-way control');
      assert.equal(host.directPath(), 'direct');
      assert.equal((await request('status')).path, 'direct');
    } finally {
      host.stop(false);
      try {
        if (guest.connected) await request('stop');
      } finally {
        const kill = setTimeout(() => guest.kill(), 3000);
        try { await exited; } finally { clearTimeout(kill); await service.close(); }
      }
    }
  });
}
