
const ZE = [0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320],
  tT = [0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160],
  eT = [44100, 48e3, 32e3],
  nT = 529;


function id(e, t) {
  if (t + 4 > e.length) return null;
  const n = e[t + 1];
  if (e[t] !== 255 || (n & 224) !== 224) return null;
  const s = n >> 3 & 3,
    o = n >> 1 & 3;
  if (s === 1 || o !== 1) return null;
  const i = e[t + 2],
    r = i >> 4 & 15,
    a = i >> 2 & 3;
  if (r === 0 || r === 15 || a === 3) return null;
  const l = s === 3,
    c = (l ? ZE : tT)[r] * 1e3;
  let d = eT[a];
  s === 2 ? d >>= 1 : s === 0 && (d >>= 2);
  const h = i >> 1 & 1,
    u = (e[t + 3] >> 6 & 3) === 3 ? 1 : 2,
    f = l ? 1152 : 576,
    y = Math.floor(f / 8 * c / d) + h;
  return y < 24 ? null : {
    len: y,
    rate: d,
    ch: u,
    spf: f,
    mpeg1: l
  }
}


function ok(e, t, n) {
  const s = n.mpeg1 ? n.ch === 1 ? 17 : 32 : n.ch === 1 ? 9 : 17;
  for (const i of [t + 4 + s, t + 6 + s]) {
    if (i + 8 > e.length) continue;
    const r = String.fromCharCode(e[i], e[i + 1], e[i + 2], e[i + 3]);
    if (r === "Xing" || r === "Info") {
      const a = e[i + 4] << 24 | e[i + 5] << 16 | e[i + 6] << 8 | e[i + 7];
      let l = i + 8;
      a & 1 && (l += 4), a & 2 && (l += 4), a & 4 && (l += 100), a & 8 && (l += 4);
      let c = null;
      if (l + 24 <= e.length && l + 24 <= t + n.len) {
        const d = e[l + 21] << 4 | e[l + 22] >> 4;
        d > 0 && d < 3e3 && (c = d)
      }
      return {
        isMeta: !0,
        encoderDelay: c
      }
    }
  }
  const o = t + 4 + 32;
  return o + 4 <= e.length && String.fromCharCode(e[o], e[o + 1], e[o + 2], e[o + 3]) === "VBRI" ? {
    isMeta: !0,
    encoderDelay: null
  } : {
    isMeta: !1,
    encoderDelay: null
  }
}


function ik(e) {
  let t = 0;
  e.length > 10 && e[0] === 73 && e[1] === 68 && e[2] === 51 && (t = 10 + ((e[6] & 127) << 21 | (e[7] & 127) << 14 | (e[8] & 127) << 7 | e[9] & 127) + (e[5] & 16 ? 10 : 0));
  const n = Math.min(e.length - 4, t + (1 << 20));
  for (; t <= n;) {
    const s = id(e, t);
    if (s && (t + s.len + 4 > e.length || id(e, t + s.len))) return {
      at: t,
      f: s
    };
    t++
  }
  return null
}


function g2(e) {
  const t = new Uint8Array(e),
    n = ik(t);
  if (!n) return 0;
  const s = ok(t, n.at, n.f);
  return s.isMeta ? (n.f.spf + (s.encoderDelay ?? 576)) / n.f.rate : 0
}

class ww {

  constructor(t) {
    this.buf = t, this.dv = new DataView(t)
  }

  dv;

  pos = 0;

  u1() {
    return this.dv.getUint8(this.pos++)
  }

  u2() {
    const t = this.dv.getUint16(this.pos, !1);
    return this.pos += 2, t
  }

  u4() {
    const t = this.dv.getUint32(this.pos, !1);
    return this.pos += 4, t
  }

  fourcc() {
    const t = String.fromCharCode(this.dv.getUint8(this.pos), this.dv.getUint8(this.pos + 1), this.dv.getUint8(this.pos + 2), this.dv.getUint8(this.pos + 3));
    return this.pos += 4, t
  }

  bytes(t) {
    const n = new Uint8Array(this.buf, this.pos, t);
    return this.pos += t, n
  }

  utf16be(t) {
    let n = "";
    const s = this.pos + t;
    for (; this.pos + 1 < s;) {
      const o = this.dv.getUint16(this.pos, !1);
      if (this.pos += 2, o === 0) break;
      n += String.fromCharCode(o)
    }
    return this.pos = s, n
  }

}


function yn(e, t) {
  const n = t ?? {
      beats: [],
      memoryCues: [],
      hotCues: [],
      waveformPreview: null,
      waveformDetail: null,
      waveformColorDetail: null,
      waveformColorPreview: null,
      waveform3Band: null,
      waveform3BandPreview: null,
      path: null
    },
    s = new ww(e);
  if (s.fourcc() !== "PMAI") throw new Error("not an ANLZ file (bad PMAI magic)");
  const o = s.u4(),
    i = s.u4();
  let r = o;
  const a = Math.min(i, e.byteLength);
  for (; r + 12 <= a;) {
    const l = new ww(e);
    l.pos = r;
    const c = l.fourcc(),
      d = l.u4(),
      h = l.u4();
    if (h < 12 || r + h > a) break;
    const u = r + d,
      f = h - d;
    try {
      pI(c, e, u, f, l, n)
    } catch {}
    r += h
  }
  return n
}


function pI(e, t, n, s, o, i) {
  switch (e) {
    case "PQTZ": {
      o.u4(), o.u4();
      const r = o.u4(),
        a = [];
      for (let l = 0; l < r && !(o.pos + 8 > t.byteLength); l++) a.push({
        beatNumber: o.u2(),
        tempo: o.u2(),
        timeMs: o.u4() | 0
      });
      a.length && (i.beats = a);
      break
    }
    case "PCOB": {
      const r = o.u4();
      o.u2();
      const a = o.u2();
      o.u4();
      const l = [];
      for (let c = 0; c < a; c++) {
        const d = mI(o, t);
        if (!d) break;
        l.push(d)
      }
      r === 0 ? i.memoryCues = Eh(i.memoryCues, l) : i.hotCues = Eh(i.hotCues, l);
      break
    }
    case "PCO2": {
      const r = o.u4(),
        a = o.u2();
      o.u2();
      const l = [];
      for (let c = 0; c < a; c++) {
        const d = yI(o, t);
        if (!d) break;
        l.push(d)
      }
      r === 0 ? i.memoryCues = Eh(i.memoryCues, l) : i.hotCues = Eh(i.hotCues, l);
      break
    }
    case "PWAV": {
      const r = o.u4();
      o.u4(), i.waveformPreview = new Uint8Array(t, o.pos, Math.min(r, t.byteLength - o.pos));
      break
    }
    case "PWV3": {
      o.u4();
      const r = o.u4();
      o.u4(), i.waveformDetail = new Uint8Array(t, o.pos, Math.min(r, t.byteLength - o.pos));
      break
    }
    case "PWV5": {
      o.u4();
      const r = o.u4();
      o.u4(), i.waveformColorDetail = new Uint8Array(t, o.pos, Math.min(r * 2, t.byteLength - o.pos));
      break
    }
    case "PWV4": {
      o.u4();
      const r = o.u4();
      o.u4(), i.waveformColorPreview = new Uint8Array(t, o.pos, Math.min(r * 6, t.byteLength - o.pos));
      break
    }
    case "PWV7":
    case "PWV6": {
      const r = o.u4(),
        a = o.u4();
      if (r !== 3) break;
      const l = new Uint8Array(t, n, Math.min(a * 3, s, t.byteLength - n));
      e === "PWV7" ? i.waveform3Band = l : i.waveform3BandPreview = l;
      break
    }
    case "PPTH": {
      const r = o.u4();
      i.path = o.utf16be(Math.min(r, t.byteLength - o.pos));
      break
    }
  }
}


function mI(e, t) {
  if (e.pos + 12 > t.byteLength || e.fourcc() !== "PCPT") return null;
  e.u4();
  const s = e.u4(),
    o = e.pos - 12,
    i = e.u4();
  e.u4(), e.u4(), e.u2(), e.u2();
  const r = e.u1();
  e.u1(), e.u2();
  const a = e.u4(),
    l = e.u4();
  return e.pos = o + s, a === 4294967295 ? null : {
    hotCue: i,
    type: r,
    timeMs: a,
    loopTimeMs: l === 4294967295 ? null : l
  }
}


function yI(e, t) {
  if (e.pos + 12 > t.byteLength || e.fourcc() !== "PCP2") return null;
  e.u4();
  const s = e.u4(),
    o = e.pos - 12,
    i = e.u4(),
    r = e.u1();
  e.u1(), e.u2();
  const a = e.u4(),
    l = e.u4();
  e.u1(), e.bytes(7), e.u2(), e.u2();
  let c, d = 0,
    h = 0,
    u = 0,
    f = 0;
  if (e.pos + 4 <= o + s) {
    const y = e.u4();
    y > 0 && e.pos + y <= o + s ? c = e.utf16be(y) : y > 0 && (e.pos = o + s), e.pos + 4 <= o + s && (d = e.u1(), h = e.u1(), u = e.u1(), f = e.u1())
  }
  return e.pos = o + s, a === 4294967295 ? null : {
    hotCue: i,
    type: r,
    timeMs: a,
    loopTimeMs: l === 4294967295 ? null : l,
    color: {
      r: h,
      g: u,
      b: f
    },
    colorCode: d,
    comment: c
  }
}


function Eh(e, t) {
  return e.length ? t.length && t.some(s => s.color) ? t : e : t
}


function rf(e, t, n, s) {
  if (!(n > 0)) return Math.max(0, e - s);
  const o = 60 / n,
    i = o * 4,
    r = Number.isFinite(t) && t >= 1 ? Math.round(t) : 1;
  let a = e - s - (r - 1) % 4 * o;
  return a < -i && (a += Math.ceil((-i - a) / i - 1e-9) * i), a
}


function O2(e) {
  if (!e.length) return {
    bpm: 0,
    firstBeatSec: 0,
    variable: !1,
    downbeats: []
  };
  const n = new Set(e.map(r => r.tempo)).size > 1;
  let s = e[0].tempo / 100;
  if (!n && e.length > 16) {
    const r = (e[e.length - 1].timeMs - e[0].timeMs) / (e.length - 1),
      a = r > 0 ? 6e4 / r : 0;
    a > 0 && Math.abs(a - s) < .02 && (s = a)
  }
  const o = e[0].timeMs / 1e3,
    i = e.filter(r => r.beatNumber === 1).map(r => r.timeMs / 1e3);
  return {
    bpm: s,
    firstBeatSec: o,
    variable: n,
    downbeats: i
  }
}
function readPreparedBeatGrid(beats, skew) {
  const unavailable = {prepared: false, bpm: 0, firstBeatSec: 0, variable: false, beats: []};
  if (beats.length < 2 || beats.length > 500000) return unavailable;
  let previous = -1;
  for (const beat of beats) {
    if (beat.timeMs <= previous || beat.timeMs > 86400000 || beat.tempo < 2000 || beat.tempo > 40000)
      return unavailable;
    previous = beat.timeMs;
  }
  const grid = O2(beats);
  if (grid.bpm < 20 || grid.bpm > 400) return unavailable;
  const firstBeatSec = rf(beats[0].timeMs / 1000, beats[0].beatNumber, grid.bpm, skew);
  const mapped = [];
  for (const beat of beats) {
    const timeSec = Math.max(0, beat.timeMs / 1000 - skew);
    // Decoder delay can move multiple otherwise valid beats before sample
    // zero. Retain one at the boundary instead of importing duplicate times.
    if (timeSec === 0 && mapped.length) continue;
    mapped.push({...beat, timeSec});
  }
  if (mapped.length < 2 || !Number.isFinite(firstBeatSec) || Math.abs(firstBeatSec) > 86400)
    return unavailable;
  return {prepared: true, bpm: grid.bpm, firstBeatSec, variable: grid.variable, beats: mapped};
}
export {yn,rf,O2,g2,readPreparedBeatGrid};
