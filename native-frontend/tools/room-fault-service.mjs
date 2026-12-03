// Isolated acceptance fault fixture only; never copied into the desktop runtime.
import http from 'node:http';
import {WebSocket, WebSocketServer} from '../../services/private/vendor/ws/wrapper.mjs';

const DIRECT_SIGNALS = new Set(['offer', 'answer', 'ice']);

function pairMatches(a, b, pair) {
  return (a === pair[0] && b === pair[1]) || (a === pair[1] && b === pair[0]);
}

function shouldWithhold(message, peer, pair) {
  if (!peer || !message?.to || !pairMatches(peer, message.to, pair)) return false;
  if (DIRECT_SIGNALS.has(message.t)) return true;
  return message.t === 'relay' && message.data?.t === 'syzygy-direct-hello';
}

export async function startFaultProxy(upstream, pair) {
  const upstreamUrl = new URL(upstream);
  const upstreamBase = upstreamUrl.href.replace(/\/$/, '');
  const upstreamSignal = upstreamBase.replace(/^http/, 'ws') + '/signal';
  const server = http.createServer((request, response) => {
    const target = new URL(request.url, upstreamUrl);
    const forwarded = http.request({
      hostname: target.hostname, port: target.port,
      path: target.pathname + target.search, method: request.method,
      headers: {...request.headers, host: target.host}
    }, result => {
      response.writeHead(result.statusCode, result.headers);
      result.pipe(response);
    });
    forwarded.on('error', () => {
      if (!response.headersSent) response.writeHead(502);
      response.end();
    });
    request.pipe(forwarded);
  });

  const wss = new WebSocketServer({noServer: true, maxPayload: 4 * 1024 * 1024,
                                   perMessageDeflate: false});
  server.on('upgrade', (request, socket, head) => {
    if (request.url?.split('?')[0] !== '/signal') {
      socket.end('HTTP/1.1 404 Not Found\r\n\r\n');
      return;
    }
    wss.handleUpgrade(request, socket, head, client => wss.emit('connection', client));
  });

  wss.on('connection', client => {
    const upstreamSocket = new WebSocket(upstreamSignal, {
      handshakeTimeout: 5000, maxPayload: 4 * 1024 * 1024,
      perMessageDeflate: false, followRedirects: false
    });
    const pending = [];
    let peer = '';
    const forward = (data, binary) => {
      if (upstreamSocket.readyState === WebSocket.OPEN) {
        upstreamSocket.send(data, {binary});
      } else {
        pending.push({data, binary});
      }
    };
    upstreamSocket.on('open', () => {
      while (pending.length) {
        const item = pending.shift();
        upstreamSocket.send(item.data, {binary: item.binary});
      }
    });
    upstreamSocket.on('message', (data, binary) => {
      if (client.readyState === WebSocket.OPEN) client.send(data, {binary});
    });
    upstreamSocket.on('close', () => client.close(1000, 'upstream closed'));
    upstreamSocket.on('error', () => {});

    client.on('message', (data, binary) => {
      if (binary) {
        forward(data, true);
        return;
      }
      let message;
      try { message = JSON.parse(data.toString()); } catch { forward(data, false); return; }
      if (message?.t === 'join' && typeof message.peer === 'string') peer = message.peer;
      if (shouldWithhold(message, peer, pair)) return;
      forward(data, false);
    });
    client.on('close', () => upstreamSocket.close());
    client.on('error', () => upstreamSocket.close());
  });

  await new Promise((resolve, reject) => {
    server.once('error', reject);
    server.listen(0, '127.0.0.1', resolve);
  });
  return {
    url: `http://127.0.0.1:${server.address().port}`,
    withheldPair: [...pair],
    async close() {
      for (const client of wss.clients) client.terminate();
      await new Promise(resolve => wss.close(resolve));
      await new Promise(resolve => server.close(resolve));
    }
  };
}

export {pairMatches, shouldWithhold};
