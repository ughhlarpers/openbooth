export const SESSION_PROTOCOL = 21;
// Public STUN provides address discovery only; it does not relay audio/data.
export const PUBLIC_STUN = [{urls:'stun:stun.cloudflare.com:3478'}];

export function serviceOptions(env = process.env) {
  function integer(key, fallback, min, max) {
    const value = env[key] === undefined ? fallback : Number(env[key]);
    if (!Number.isInteger(value) || value < min || value > max)
      throw new Error(`${key} must be an integer between ${min} and ${max}`);
    return value;
  }
  const ice = JSON.parse(env.ICE_SERVERS || JSON.stringify(PUBLIC_STUN));
  if (!Array.isArray(ice) || ice.length > 8 || ice.some(server => {
    const urls = Array.isArray(server?.urls) ? server.urls : [server?.urls];
    return !urls.length || urls.some(url => typeof url !== 'string' || !/^stuns?:[^\s/]+(?::\d+)?$/.test(url));
  })) throw new Error('ICE_SERVERS must contain STUN URLs only; [] disables external discovery');
  if (env.TRUST_PROXY !== undefined && !['true','false'].includes(env.TRUST_PROXY))
    throw new Error('TRUST_PROXY must be true or false');
  const metricsToken = env.METRICS_TOKEN ?? '';
  if (metricsToken && metricsToken.length < 32) throw new Error('METRICS_TOKEN requires at least 32 characters');
  return {
    host:env.HOST ?? '127.0.0.1', port:integer('PORT',8787,0,65535), ice,
    maxRooms:integer('MAX_ROOMS',100,1,10000), maxPeers:integer('MAX_PEERS',2,2,4),
    maxRoomsPerIP:integer('MAX_ROOMS_PER_IP',10,1,1000),
    maxSockets:integer('MAX_SOCKETS',400,4,40000),
    maxSocketsPerIP:integer('MAX_SOCKETS_PER_IP',16,4,4000),
    requestsPerMinute:integer('REQUESTS_PER_MINUTE',180,10,100000),
    maxRateEntries:integer('MAX_RATE_ENTRIES',10000,1,1000000),
    idleMs:integer('IDLE_MS',600000,1000,86400000),
    graceMs:integer('RECONNECT_GRACE_MS',15000,1000,120000),
    trustProxy:env.TRUST_PROXY === 'true', metricsToken
  };
}
