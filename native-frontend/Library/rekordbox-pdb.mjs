var W = Object.defineProperty;

var h = (n, s) => W(n, "name", {
  value: s,
  configurable: !0
});

const g = {
    tracks: 0,
    genres: 1,
    artists: 2,
    albums: 3,
    labels: 4,
    keys: 5,
    colors: 6,
    playlistTree: 7,
    playlistEntries: 8,
    artwork: 13,
    columns: 16,
    history: 19
  },
  X = 40,
  O = 36,
  G = new TextDecoder("utf-8");


function T(n, s) {
  const r = n.getUint8(s);
  if (r & 1) {
    const u = (r >> 1) - 1;
    return G.decode(new Uint8Array(n.buffer, n.byteOffset + s + 1, Math.max(0, u)))
  }
  if (r === 64) {
    const u = n.getUint16(s + 1, !0) - 4;
    return G.decode(new Uint8Array(n.buffer, n.byteOffset + s + 4, Math.max(0, u)))
  }
  if (r === 144) {
    const u = n.getUint16(s + 1, !0) - 4;
    let c = "";
    for (let o = 0; o + 1 < u; o += 2) c += String.fromCharCode(n.getUint16(s + 4 + o, !0));
    return c
  }
  return ""
}

h(T, "readString");


function k(n, s, r, u, c) {
  let o = 0;
  const a = h((f, d) => {
    o++, u(f, d)
  }, "counted");
  let l = r.firstPage;
  const p = new Set;
  let b = !1;
  for (let f = 0; f < 4096 && !(l === 0 || p.has(l)); f++) {
    p.add(l);
    const d = l * s;
    if (d + s > n.byteLength) break;
    const m = n.getUint32(d + 12, !0);
    if (H(n, s, d, r.type, a), l === r.lastPage) {
      b = !0;
      break
    }
    l = m
  }
  if (!b || o === 0) {
    const f = o;
    w(n, s, r.type, a, p), !b && o > f && c?.brokenChains.push({
      table: r.type,
      recovered: o - f
    })
  }
}

h(k, "walkTable");


function H(n, s, r, u, c) {
  const o = n.getUint32(r + 8, !0);
  if ((n.getUint8(r + 27) & 64) !== 0 || o !== u) return;
  const l = n.getUint8(r + 24) | n.getUint8(r + 25) << 8 | n.getUint8(r + 26) << 16,
    p = Math.min(l & 8191, Math.floor(s / O) * 16),
    b = p > 0 ? Math.floor((p - 1) / 16) + 1 : 0,
    f = r + s;
  for (let d = 0; d < b; d++) {
    const m = f - O * d,
      I = n.getUint16(m - 4, !0),
      M = Math.min(16, p - d * 16);
    for (let P = 0; P < M; P++) {
      if (!(I & 1 << P)) continue;
      const S = n.getUint16(m - 6 - 2 * P, !0);
      try {
        c(n, r + X + S)
      } catch {}
    }
  }
}

h(H, "pageRows");


function w(n, s, r, u, c) {
  const o = Math.floor(n.byteLength / s);
  for (let a = 1; a < o; a++)
    if (!c?.has(a)) try {
      H(n, s, a * s, r, u)
    } catch {}
}

h(w, "scanTable");


function v(n) {
  if (n.byteLength < 28) return {
    lenPage: 4096,
    nextUnusedPage: 0,
    tables: []
  };
  const s = n.getUint32(4, !0) || 4096,
    r = Math.min(n.getUint32(8, !0), 256),
    u = n.getUint32(12, !0),
    c = [];
  for (let o = 0; o < r; o++) {
    const a = 28 + o * 16;
    if (a + 16 > n.byteLength) break;
    c.push({
      type: n.getUint32(a, !0),
      firstPage: n.getUint32(a + 8, !0),
      lastPage: n.getUint32(a + 12, !0)
    })
  }
  return {
    lenPage: s,
    nextUnusedPage: u,
    tables: c
  }
}

h(v, "readTables");

const tt = 21,
  et = 10,
  nt = 14,
  st = 17,
  rt = 19,
  ot = 20;


function at(n) {
  const s = new DataView(n),
    {
      lenPage: r,
      nextUnusedPage: u,
      tables: c
    } = v(s),
    o = {
      brokenChains: []
    },
    a = new Map,
    l = new Map,
    p = new Map,
    b = new Map,
    f = [],
    d = c.find(t => t.type === g.keys) ?? {
      type: g.keys,
      firstPage: 0,
      lastPage: 0
    };
  k(s, r, d, (t, e) => {
    const i = t.getUint32(e, !0);
    a.set(i, T(t, e + 8))
  }, o);
  const m = c.find(t => t.type === g.genres) ?? {
    type: g.genres,
    firstPage: 0,
    lastPage: 0
  };
  k(s, r, m, (t, e) => {
    const i = t.getUint32(e, !0);
    p.set(i, T(t, e + 4))
  }, o);
  const I = c.find(t => t.type === g.artists) ?? {
    type: g.artists,
    firstPage: 0,
    lastPage: 0
  };
  k(s, r, I, (t, e) => {
    const i = t.getUint16(e, !0),
      U = t.getUint32(e + 4, !0),
      y = i === 100 ? t.getUint16(e + 10, !0) : t.getUint8(e + 9);
    l.set(U, T(t, e + y))
  }, o);
  const M = c.find(t => t.type === g.albums) ?? {
    type: g.albums,
    firstPage: 0,
    lastPage: 0
  };
  k(s, r, M, (t, e) => {
    const i = t.getUint16(e, !0),
      U = t.getUint32(e + 8, !0),
      y = t.getUint32(e + 12, !0),
      A = i & 4 ? t.getUint16(e + 22, !0) : t.getUint8(e + 21),
      x = T(t, e + A);
    y && x && b.set(y, {
      id: y,
      artistId: U,
      name: x
    })
  }, o);
  const P = new Map,
    S = c.find(t => t.type === g.playlistTree) ?? {
      type: g.playlistTree,
      firstPage: 0,
      lastPage: 0
    };
  k(s, r, S, (t, e) => {
    const i = t.getUint32(e + 12, !0);
    P.set(i, {
      id: i,
      parentId: t.getUint32(e, !0),
      sortOrder: t.getUint32(e + 8, !0),
      isFolder: t.getUint32(e + 16, !0) > 0,
      name: T(t, e + 20)
    })
  }, o);
  const _ = [],
    N = c.find(t => t.type === g.playlistEntries) ?? {
      type: g.playlistEntries,
      firstPage: 0,
      lastPage: 0
    };
  {
    const t = new Set;
    k(s, r, N, (e, i) => {
      const U = {
          entryIndex: e.getUint32(i, !0),
          trackId: e.getUint32(i + 4, !0),
          playlistId: e.getUint32(i + 8, !0)
        },
        y = `${U.playlistId}/${U.entryIndex}/${U.trackId}`;
      t.has(y) || (t.add(y), _.push(U))
    }, o)
  }
  const L = new Map,
    F = c.find(t => t.type === g.artwork) ?? {
      type: g.artwork,
      firstPage: 0,
      lastPage: 0
    };
  k(s, r, F, (t, e) => {
    const i = t.getUint32(e, !0);
    L.set(i, T(t, e + 4))
  }, o);
  const D = new Set,
    $ = c.find(t => t.type === g.tracks) ?? {
      type: g.tracks,
      firstPage: 0,
      lastPage: 0
    };
  return k(s, r, $, (t, e) => {
    if (t.getUint16(e, !0) !== 36) return;
    const U = t.getUint32(e + 8, !0),
      y = t.getUint32(e + 16, !0),
      A = t.getUint32(e + 28, !0),
      x = t.getUint32(e + 32, !0),
      z = t.getUint32(e + 52, !0),
      B = t.getUint32(e + 56, !0),
      Z = t.getUint32(e + 60, !0),
      C = t.getUint32(e + 64, !0),
      K = t.getUint32(e + 68, !0),
      R = t.getUint32(e + 72, !0),
      V = t.getUint16(e + 80, !0),
      Y = t.getUint16(e + 84, !0),
      j = t.getUint8(e + 89);
    if (D.has(R)) return;
    D.add(R);
    const q = e + 94,
      E = h(J => {
        const Q = t.getUint16(q + J * 2, !0);
        return T(t, e + Q)
      }, "str");
    f.push({
      id: R,
      artworkId: A,
      title: E(st),
      artist: l.get(K) ?? "",
      genre: p.get(Z) ?? "",
      albumId: C,
      album: b.get(C)?.name ?? "",
      bpm: B / 100,
      keyId: x,
      key: a.get(x) ?? "",
      durationSec: Y,
      sampleRate: U,
      trackNumber: z,
      rating: j,
      year: V,
      analyzePath: E(nt),
      filePath: E(ot),
      filename: E(rt),
      dateAdded: E(et),
      fileSize: y
    })
  }, o), o.pagesPresent = Math.floor(n.byteLength / r), o.nextUnusedPage = u, o.ok = o.brokenChains.length === 0, {
    tracks: f,
    keys: a,
    artists: l,
    genres: p,
    albums: b,
    playlists: P,
    playlistEntries: _,
    artworkPaths: L,
    health: o
  }
}

h(at, "parsePdb");

export {
  g as TABLE, at as parsePdb
};

