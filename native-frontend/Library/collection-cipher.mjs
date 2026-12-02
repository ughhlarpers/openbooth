var H = Object.defineProperty;
var d = (i, f) => H(i, "name", {
  value: f,
  configurable: !0
});
const U = d(() => {
    const i = globalThis.crypto;
    if (!i || !i.subtle) throw new Error("WebCrypto (crypto.subtle) unavailable in this environment");
    return i.subtle
  }, "SUBTLE"),
  x = new Uint8Array([83, 81, 76, 105, 116, 101, 32, 102, 111, 114, 109, 97, 116, 32, 51, 0]),
  T = Object.freeze({
    pageSize: 4096,
    kdfIter: 256e3,
    hmacKdfIter: 2,
    reserve: 80,
    saltMask: 58
  });
async function I(i, f, a, s) {
  const e = U(),
    r = await e.importKey("raw", i, "PBKDF2", !1, ["deriveBits"]),
    t = await e.deriveBits({
      name: "PBKDF2",
      hash: "SHA-512",
      salt: f,
      iterations: a
    }, r, s * 8);
  return new Uint8Array(t)
}
d(I, "pbkdf2Sha512");
async function W(i, f, a) {
  const s = U(),
    e = new Uint8Array(16).fill(16),
    r = a.subarray(a.length - 16),
    t = new Uint8Array(await s.encrypt({
      name: "AES-CBC",
      iv: r
    }, i, e)),
    o = new Uint8Array(a.length + 16);
  o.set(a, 0), o.set(t.subarray(0, 16), a.length);
  const n = await s.decrypt({
    name: "AES-CBC",
    iv: f
  }, i, o);
  return new Uint8Array(n)
}
d(W, "cbcDecryptNoPad");
async function K(i, f, a, s) {
  const e = f.subarray(0, 16),
    r = a instanceof Uint8Array ? a : new TextEncoder().encode(a),
    t = await I(r, e, s.kdfIter, 32);
  return i.importKey("raw", t, "AES-CBC", !1, ["encrypt", "decrypt"])
}
d(K, "deriveKey");
async function $(i, f, a = {}) {
  const s = {
      ...T,
      ...a
    },
    e = U(),
    r = i instanceof Uint8Array ? i : new Uint8Array(i),
    {
      pageSize: t,
      reserve: o
    } = s;
  if (r.length < t || r.length % t !== 0) throw new Error(`file size ${r.length} is not a whole number of ${t}-byte pages`);
  const n = await K(e, r, f, s),
    g = new Uint8Array(r.length),
    y = r.length / t,
    m = t - o,
    w = 128;
  for (let l = 0; l < y; l += w) {
    const A = [];
    for (let u = l; u < Math.min(l + w, y); u++) A.push(N(e, n, r, g, u, t, o, m));
    await Promise.all(A)
  }
  for (let l = 0; l < 16; l++)
    if (g[l] !== x[l]) throw new Error("decryption did not yield a SQLite header \u2014 wrong key or cipher parameters");
  return g
}
d($, "decryptSqlcipher");
async function F(i, f, a, s, e, r, t, o, n) {
  const g = r === 0 ? 16 : 0,
    y = a.subarray(s + n, s + n + 16),
    m = a.subarray(s + g, s + n),
    w = await W(f, y, m),
    l = r * t;
  r === 0 ? (e.set(x, 0), e.set(w, 16)) : e.set(w, l), e.set(a.subarray(s + n, s + t), l + n)
}
d(F, "decryptPageAt");
async function N(i, f, a, s, e, r, t, o) {
  const n = e * r,
    g = e === 0 ? 16 : 0,
    y = o,
    m = a.subarray(n + o, n + o + 16),
    w = a.subarray(n + g, n + y),
    l = await W(f, m, w);
  e === 0 ? (s.set(x, 0), s.set(l, 16)) : s.set(l, n), s.set(a.subarray(n + o, n + r), n + o)
}
d(N, "decryptPage");
const E = 32,
  C = 24,
  Q = [931071618, 931071619];
async function j(i, f, a, s = {}) {
  const e = {
      ...T,
      ...s
    },
    r = await $(i, a, s),
    t = {
      applied: 0,
      frames: 0,
      skippedUncommitted: 0,
      skippedStaleSalt: 0,
      grewToPages: 0
    },
    o = f instanceof Uint8Array ? f : f ? new Uint8Array(f) : null;
  if (!o || o.length < E + C) return {
    image: r,
    wal: t
  };
  const n = new DataView(o.buffer, o.byteOffset, o.byteLength),
    g = n.getUint32(0, !1);
  if (!Q.includes(g)) return {
    image: r,
    wal: {
      ...t,
      error: `not a WAL file (magic 0x${g.toString(16)})`
    }
  };
  const y = n.getUint32(8, !1);
  if (y !== e.pageSize) return {
    image: r,
    wal: {
      ...t,
      error: `WAL page size ${y} != db ${e.pageSize}`
    }
  };
  const m = n.getUint32(16, !1),
    w = n.getUint32(20, !1),
    l = C + y,
    A = Math.floor((o.length - E) / l);
  t.frames = A;
  const u = new Map;
  let v = -1,
    k = 0;
  for (let c = 0; c < A; c++) {
    const p = E + c * l;
    if (n.getUint32(p + 8, !1) !== m || n.getUint32(p + 12, !1) !== w) {
      t.skippedStaleSalt++;
      continue
    }
    const b = n.getUint32(p + 0, !1),
      S = n.getUint32(p + 4, !1);
    b < 1 || (u.set(b, c), S !== 0 && (v = c, k = S))
  }
  if (v < 0) return {
    image: r,
    wal: t
  };
  // Rebuild from the committed prefix. A later uncommitted version of a page
  // must not erase that page's earlier committed frame.
  u.clear();
  for (let frame = 0; frame < A; ++frame) {
    const at = E + frame * l;
    if (n.getUint32(at + 8, false) !== m || n.getUint32(at + 12, false) !== w) continue;
    const page = n.getUint32(at, false);
    if (page < 1) continue;
    if (frame > v) { ++t.skippedUncommitted; continue; }
    if (page <= k) u.set(page, frame);
  }
  let h = r;
  const P = k * e.pageSize;
  if (P > h.length) {
    const c = new Uint8Array(P);
    c.set(h, 0), h = c, t.grewToPages = k
  }
  if (P < h.length) h = h.subarray(0, P);
  const z = U(),
    M = await K(z, i instanceof Uint8Array ? i : new Uint8Array(i), a, e),
    _ = e.pageSize - e.reserve,
    L = [...u.entries()],
    B = 128;
  for (let c = 0; c < L.length; c += B) {
    const p = [];
    for (const [b, S] of L.slice(c, c + B)) {
      const D = E + S * l + C;
      p.push(F(z, M, o, D, h, b - 1, e.pageSize, e.reserve, _))
    }
    await Promise.all(p), t.applied += p.length
  }
  for (let c = 0; c < 16; c++)
    if (h[c] !== x[c]) throw new Error("WAL replay produced a non-SQLite header \u2014 refusing to hand back a corrupt image");
  return {
    image: h,
    wal: t
  }
}
d(j, "decryptSqlcipherWithWal");
export {
  T as SQLCIPHER4, $ as decryptSqlcipher, j as decryptSqlcipherWithWal
};
