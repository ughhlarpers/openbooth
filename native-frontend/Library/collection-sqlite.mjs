var v = Object.defineProperty;
var h = (l, e) => v(l, "name", {
  value: e,
  configurable: !0
});
const k = "SQLite format 3\0";

function A(l, e, t) {
  let n = "";
  for (let i = 0; i < t; i++) n += String.fromCharCode(l[e + i]);
  return n
}
h(A, "ascii");

function b(l, e) {
  let t = 0;
  for (let n = 0; n < 8; n++) {
    const i = l[e + n];
    if (t = t * 128 + (i & 127), (i & 128) === 0) return [t, n + 1]
  }
  return [t * 256 + l[e + 8], 9]
}
h(b, "varint");

function _(l, e, t) {
  let n = 0;
  for (let c = 0; c < t; c++) n = n * 256 + l[e + c];
  const i = 2 ** (t * 8);
  return n >= i / 2 ? n - i : n
}
h(_, "sint");

function N(l, e) {
  let t = 0n;
  for (let n = 0; n < 8; n++) t = t << 8n | BigInt(l[e + n]);
  return t >= 1n << 63n && (t -= 1n << 64n), t >= BigInt(Number.MIN_SAFE_INTEGER) && t <= BigInt(Number.MAX_SAFE_INTEGER) ? Number(t) : t
}
h(N, "sint64");
const C = new TextDecoder("utf-8"),
  R = new TextDecoder("utf-16le"),
  T = new TextDecoder("utf-16be");
class y {
  static {
    h(this, "SqliteDb")
  }
  constructor(e) {
    if (A(e, 0, 16) !== k) throw new Error("not a SQLite database (bad header magic)");
    this.u8 = e;
    const t = new DataView(e.buffer, e.byteOffset, e.byteLength);
    let n = t.getUint16(16);
    this.pageSize = n === 1 ? 65536 : n, this.reserve = e[20], this.usable = this.pageSize - this.reserve;
    const i = t.getUint32(56);
    this.decoder = i === 2 ? R : i === 3 ? T : C, this.schema = this._readSchema()
  }
  tables() {
    return [...this.schema.keys()]
  }
  has(e) {
    return this.schema.has(e)
  }
  columns(e) {
    const t = this.schema.get(e);
    return t ? t.columns.slice() : []
  }
  all(e) {
    const t = this.schema.get(e);
    if (!t) throw new Error(`no such table: ${e}`);
    const n = [];
    this._walk(t.rootPage, n);
    const i = t.columns,
      c = t.intPkIndex;
    return n.map(a => {
      const o = {};
      for (let s = 0; s < i.length; s++) {
        let r = s < a.values.length ? a.values[s] : null;
        r == null && s === c && (r = a.rowid), o[i[s]] = r
      }
      return o
    })
  }
  _readSchema() {
    const e = [];
    this._walk(1, e);
    const t = new Map;
    for (const n of e) {
      const [i, c, , a, o] = n.values;
      if (i !== "table" || typeof c == "string" && c.startsWith("sqlite_")) continue;
      const s = M(typeof o == "string" ? o : "");
      t.set(c, {
        rootPage: Number(a),
        columns: s.columns,
        intPkIndex: s.intPkIndex
      })
    }
    return t
  }
  _walk(e, t) {
    const n = this.u8,
      i = (e - 1) * this.pageSize,
      c = i + (e === 1 ? 100 : 0),
      a = n[c],
      o = n[c + 3] << 8 | n[c + 4];
    if (a === 5) {
      const s = c + 12;
      for (let r = 0; r < o; r++) {
        const u = i + (n[s + 2 * r] << 8 | n[s + 2 * r + 1]);
        this._walk(g(n, u), t)
      }
      this._walk(g(n, c + 8), t)
    } else if (a === 13) {
      const s = c + 8;
      for (let r = 0; r < o; r++) {
        const u = i + (n[s + 2 * r] << 8 | n[s + 2 * r + 1]);
        t.push(this._leafCell(u))
      }
    } else throw new Error(`page ${e}: unexpected b-tree type 0x${a.toString(16)}`)
  }
  _leafCell(e) {
    const t = this.u8,
      [n, i] = b(t, e),
      [c, a] = b(t, e + i),
      o = e + i + a,
      s = this.usable,
      r = s - 35;
    let u;
    if (n <= r) u = t.subarray(o, o + n);
    else {
      const f = Math.floor((s - 12) * 32 / 255) - 23,
        d = f + (n - f) % (s - 4),
        p = d <= r ? d : f,
        m = new Uint8Array(n);
      m.set(t.subarray(o, o + p), 0);
      let w = p,
        x = g(t, o + p);
      for (; x !== 0 && w < n;) {
        const I = (x - 1) * this.pageSize,
          E = g(t, I),
          S = Math.min(s - 4, n - w);
        m.set(t.subarray(I + 4, I + 4 + S), w), w += S, x = E
      }
      u = m
    }
    return {
      rowid: c,
      values: this._record(u)
    }
  }
  _record(e) {
    const [t, n] = b(e, 0), i = [];
    let c = n;
    for (; c < t;) {
      const [s, r] = b(e, c);
      i.push(s), c += r
    }
    const a = [];
    let o = t;
    for (const s of i) {
      let r, u = 0;
      s === 0 ? r = null : s >= 1 && s <= 4 ? (u = s, r = _(e, o, u)) : s === 5 ? (u = 6, r = _(e, o, 6)) : s === 6 ? (u = 8, r = N(e, o)) : s === 7 ? (u = 8, r = new DataView(e.buffer, e.byteOffset + o, 8).getFloat64(0, !1)) : s === 8 ? r = 0 : s === 9 ? r = 1 : s >= 12 && s % 2 === 0 ? (u = (s - 12) / 2, r = e.slice(o, o + u)) : (u = (s - 13) / 2, r = this.decoder.decode(e.subarray(o, o + u))), a.push(r), o += u
    }
    return a
  }
}

function g(l, e) {
  return (l[e] << 24 | l[e + 1] << 16 | l[e + 2] << 8 | l[e + 3]) >>> 0
}
h(g, "be32");

function M(l) {
  const e = l.indexOf("("),
    t = l.lastIndexOf(")");
  if (e < 0 || t < e) return {
    columns: [],
    intPkIndex: -1
  };
  const n = l.slice(e + 1, t),
    i = [];
  let c = 0,
    a = "",
    o = "";
  for (const f of n) {
    if (o) {
      a += f, f === o && (o = "");
      continue
    }
    if (f === '"' || f === "`" || f === "'" || f === "[") {
      o = f === "[" ? "]" : f, a += f;
      continue
    }
    f === "(" ? c++ : f === ")" && c--, f === "," && c === 0 ? (i.push(a), a = "") : a += f
  }
  a.trim() && i.push(a);
  const s = /^(PRIMARY|UNIQUE|CHECK|FOREIGN|CONSTRAINT|KEY)\b/i,
    r = [];
  let u = -1;
  for (const f of i) {
    const d = f.trim();
    if (!d || s.test(d)) continue;
    const p = /^(`[^`]+`|"[^"]+"|\[[^\]]+\]|'[^']+'|[A-Za-z_][\w$]*)/.exec(d);
    if (!p) continue;
    const m = p[1].replace(/^[`"[']|[`"\]']$/g, "");
    /\bINTEGER\s+PRIMARY\s+KEY\b/i.test(d) && (u = r.length), r.push(m)
  }
  return {
    columns: r,
    intPkIndex: u
  }
}
h(M, "parseCreate");

function U(l) {
  return new y(l instanceof Uint8Array ? l : new Uint8Array(l))
}
h(U, "openSqlite");
export {
  y as SqliteDb, U as openSqlite, M as parseCreate
};
