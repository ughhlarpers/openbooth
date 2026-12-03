const st = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"],
  rt = [6.6, 2, 3.5, 2.3, 4.6, 4, 2.5, 5.2, 2.4, 3.7, 2.3, 3.4],
  ct = [.7097, .4653, .4761, .4942, .4537, .4737, .4541, .606, .4401, .4277, .4803, .5029],
  at = [.7507, .4877, .519, .5258, .4886, .5267, .4926, .6964, .4789, .4627, .5275, .5186],
  lt = .2,
  it = ["8B", "3B", "10B", "5B", "12B", "7B", "2B", "9B", "4B", "11B", "6B", "1B"],
  ft = ["5A", "12A", "7A", "2A", "9A", "4A", "11A", "6A", "1A", "8A", "3A", "10A"],
  ot = 8192,
  ht = 4096;


function ut(t) {
  const n = t.sampleRate,
    i = Math.max(1, Math.floor(n / 11025)),
    o = n / i,
    s = At(t, i),
    c = ot,
    f = ht,
    r = Math.max(1, Math.floor((s.length - c) / f)),
    e = new Float32Array(c);
  for (let h = 0; h < c; h++) e[h] = .5 - .5 * Math.cos(2 * Math.PI * h / (c - 1));
  const a = new Float32Array(c),
    l = new Float32Array(c),
    M = [],
    m = Math.max(1, Math.floor(r / 200));
  for (let h = 0; h < r; h += m) {
    const p = h * f;
    for (let u = 0; u < c; u++) a[u] = s[p + u] * e[u], l[u] = 0;
    bt(a, l);
    const d = new Float32Array(c / 2);
    for (let u = 0; u < c / 2; u++) d[u] = Math.sqrt(a[u] * a[u] + l[u] * l[u]);
    M.push(d)
  }
  return {
    spectra: M,
    rate: o
  }
}


function mt(t, n, i) {
  const o = [];
  for (const s of t) {
    const c = [];
    for (let f = 2; f < s.length - 1; f++) {
      if (s[f] <= s[f - 1] || s[f] <= s[f + 1]) continue;
      const r = s[f - 1],
        e = s[f],
        a = s[f + 1],
        l = r - 2 * e + a,
        M = l !== 0 ? .5 * (r - a) / l : 0,
        m = (f + M) * n / i;
      m >= 27.5 && m <= 2100 && c.push([m, e])
    }
    c.sort((f, r) => r[1] - f[1]), o.push(c.slice(0, 20))
  }
  return o
}


function Mt(t) {
  let n = 0,
    i = 0;
  for (const o of t)
    for (const [s, c] of o) {
      if (s < 80 || s > 1200) continue;
      const f = 12 * Math.log2(s / 440),
        r = f - Math.round(f);
      n += c * Math.sin(r * 2 * Math.PI), i += c * Math.cos(r * 2 * Math.PI)
    }
  return n === 0 && i === 0 ? 0 : Math.atan2(n, i) / (2 * Math.PI) * 100
}


function gt(t, n, i, o) {
  const c = new Int16Array(i / 2).fill(-1);
  for (let r = 1; r < i / 2; r++) {
    const e = r * n / i,
      a = Math.round(12 * Math.log2(e / 55) - o);
    a >= 0 && a < 60 && (c[r] = a)
  }
  const f = [];
  for (const r of t) {
    const e = new Float32Array(60);
    for (let a = 1; a < i / 2; a++) {
      const l = c[a];
      l >= 0 && (e[l] += r[a])
    }
    f.push(e)
  }
  return f
}


function dt(t) {
  const i = new Float32Array(12),
    o = new Float32Array(60),
    s = new Float32Array(60),
    c = [];
  for (const r of t) {
    let e = 0;
    for (let a = 0; a < 60; a++) r[a] > e && (e = r[a]);
    if (!(e <= 0)) {
      for (let a = 0; a < 60; a++) o[a] = Math.log1p(9 * r[a] / e) / Math.LN10;
      for (let a = 0; a < 60; a++) {
        const l = Math.max(0, a - 4),
          M = Math.min(60, a + 5);
        c.length = 0;
        for (let p = l; p < M; p++) c.push(o[p]);
        c.sort((p, d) => p - d);
        const m = c.length,
          h = m % 2 ? c[(m - 1) / 2] : (c[m / 2 - 1] + c[m / 2]) / 2;
        s[a] = Math.max(0, o[a] - h)
      }
      for (let a = 0; a < 60; a++) {
        let l = s[a];
        a + 12 < 60 && (l += .6 * s[a + 12]), a + 19 < 60 && (l += .35 * s[a + 19]), a + 24 < 60 && (l += .2 * s[a + 24]), i[(a + 9) % 12] += l
      }
    }
  }
  let f = 0;
  for (let r = 0; r < 12; r++) i[r] > f && (f = i[r]);
  if (f > 0)
    for (let r = 0; r < 12; r++) i[r] /= f;
  return i
}


function pt(t, n) {
  const i = [1, .6, .35, .2],
    o = new Float32Array(12),
    s = new Float32Array(12);
  for (const e of t) {
    if (!e.length) continue;
    const a = e[0][1];
    if (a <= 0) continue;
    const l = new Uint8Array(12);
    for (let M = 0; M < Math.min(e.length, 8); M++) {
      const [m, h] = e[M], p = h / a;
      if (p < .05) continue;
      const d = 12 * Math.log2(m / 440) - n;
      if (Math.abs(d - Math.round(d)) > .35 || (l[((Math.round(d) + 9) % 12 + 12) % 12] = 1, m < 65 || m > 2e3)) continue;
      const u = Math.log1p(9 * p) / Math.LN10;
      for (let g = 0; g < i.length; g++) {
        const b = m / (g + 1);
        if (b < 55) break;
        const N = 12 * Math.log2(b / 440) - n;
        o[((Math.round(N) + 9) % 12 + 12) % 12] += u * i[g]
      }
    }
    for (let M = 0; M < 12; M++) s[M] += l[M]
  }
  let c = 0;
  for (let e = 0; e < 12; e++) o[e] > c && (c = o[e]);
  if (c > 0)
    for (let e = 0; e < 12; e++) o[e] /= c;
  let f = 0;
  for (let e = 0; e < 12; e++) s[e] > f && (f = s[e]);
  if (f > 0)
    for (let e = 0; e < 12; e++) s[e] /= f;
  const r = new Float32Array(12);
  for (let e = 0; e < 12; e++) r[e] = .5 * o[e] + .5 * s[e];
  return r
}


function v(t) {
  const {
    spectra: n,
    rate: i
  } = ut(t), o = ot, s = mt(n, i, o), c = Mt(s), f = pt(s, c / 100), r = dt(gt(n, i, o, c / 100)), e = [];
  for (let h = 0; h < 12; h++) e.push({
    tonic: h,
    mode: "major",
    score: W(f, rt, h)
  }), e.push({
    tonic: h,
    mode: "minor",
    score: .3 * W(f, ct, h) + .7 * W(r, at, h) + lt
  });
  e.sort((h, p) => p.score - h.score);
  const a = e.filter(h => h.mode === "minor"),
    l = a[0],
    M = a[1],
    m = l.score <= 0 ? 0 : Math.max(0, (l.score - M.score) / l.score);
  return {
    tonic: l.tonic,
    mode: l.mode,
    name: `${st[l.tonic]}${l.mode==="minor"?"m":""}`,
    camelot: l.mode === "major" ? it[l.tonic] : ft[l.tonic],
    openKey: yt(l.tonic, l.mode),
    confidence: m,
    tuningCents: c,
    scores: e.slice(0, 6)
  }
}


function At(t, n) {
  const i = Math.floor(t.length / n),
    o = new Float32Array(i),
    s = t.numberOfChannels;
  for (let c = 0; c < s; c++) {
    const f = t.getChannelData(c);
    for (let r = 0; r < i; r++) o[r] += f[r * n]
  }
  if (s > 1)
    for (let c = 0; c < i; c++) o[c] /= s;
  return o
}


function W(t, n, i) {
  let o = 0,
    s = 0;
  for (let a = 0; a < 12; a++) o += t[a], s += n[a];
  o /= 12, s /= 12;
  let c = 0,
    f = 0,
    r = 0;
  for (let a = 0; a < 12; a++) {
    const l = t[(a + i) % 12] - o,
      M = n[a] - s;
    c += l * M, f += l * l, r += M * M
  }
  const e = Math.sqrt(f * r);
  return e === 0 ? 0 : c / e
}


function yt(t, n) {
  return n === "major" ? `${[1,8,3,10,5,12,7,2,9,4,11,6][t]}d` : `${[10,5,12,7,2,9,4,11,6,1,8,3][t]}m`
}


function bt(t, n) {
  const i = t.length;
  for (let o = 1, s = 0; o < i; o++) {
    let c = i >> 1;
    for (; s & c; c >>= 1) s ^= c;
    if (s ^= c, o < s) {
      let f = t[o];
      t[o] = t[s], t[s] = f, f = n[o], n[o] = n[s], n[s] = f
    }
  }
  for (let o = 2; o <= i; o <<= 1) {
    const s = -2 * Math.PI / o,
      c = Math.cos(s),
      f = Math.sin(s);
    for (let r = 0; r < i; r += o) {
      let e = 1,
        a = 0;
      for (let l = 0; l < o / 2; l++) {
        const M = t[r + l],
          m = n[r + l],
          h = t[r + l + o / 2] * e - n[r + l + o / 2] * a,
          p = t[r + l + o / 2] * a + n[r + l + o / 2] * e;
        t[r + l] = M + h, n[r + l] = m + p, t[r + l + o / 2] = M - h, n[r + l + o / 2] = m - p;
        const d = e * c - a * f;
        a = e * f + a * c, e = d
      }
    }
  }
}

const Z = 68,
  Q = 200;


function wt(t, n = {}) {
  const i = t.sampleRate,
    o = Math.max(1, Math.floor(i / 22050)),
    s = i / o,
    c = Ct(t, o),
    f = 1024,
    r = 128,
    e = s / r,
    {
      full: a,
      low: l,
      mid: M,
      bands: m
    } = xt(c, f, r, s);
  if (a.length < 32) return tt();
  const {
    lag: h,
    bpm: p
  } = It(a, e);
  let d = 0;
  for (let w = 0; w < l.length; w++) d += l[w];
  const u = (() => {
      if (d <= .001) return a;
      const w = new Float32Array(a.length);
      for (let x = 0; x < a.length; x++) w[x] = l[x] + .25 * a[x];
      return w
    })(),
    g = (w, x) => {
      const I = x ?? kt(a, l, w),
        P = Bt(u, e, w, I);
      if (P.length < 8) return null;
      const U = Nt(P),
        j = 60 / U.period;
      if (!Number.isFinite(j) || j <= 0) return null;
      const V = q(l, a, e, U.period, U.origin),
        J = U.matched / Math.max(1, P.length),
        S = Math.max(.2, 1 - U.rmsMs / 50);
      return {
        fit: U,
        beats: P,
        score: V * J * S
      }
    };
  let b = g(h);
  if (!b) return {
    ...tt(),
    coarseBpm: p,
    bpm: Y(p)
  };
  for (const w of [.5, 2]) {
    const x = h * w,
      I = 60 * e / x;
    if (I < 70 || I > 190) continue;
    const P = g(x);
    P && P.score > b.score * 1.35 && (b = P)
  } {
    const w = q(l, a, e, b.fit.period, b.fit.origin);
    if (q(l, a, e, b.fit.period, b.fit.origin + b.fit.period / 2) > w * 1.15) {
      const I = b.fit.period * e,
        P = ((b.fit.origin + b.fit.period / 2) * e % I + I) % I,
        U = g(I, P);
      U && U.score > b.score && (b = U)
    }
  }
  const N = b.fit;
  let _ = b.beats;
  const E = H(u, e, N.period, N.origin);
  let k = N.period,
    y = N.origin,
    L = 0;
  if (E) {
    const w = q(l, a, e, k, y);
    q(l, a, e, E.period, E.origin) >= w * .95 && (k = E.period, y = E.origin, L = E.resultant)
  } {
    const w = Math.round(60 / k),
      x = 60 / w,
      I = Math.abs(x - k) / k;
    if (I > 1e-9 && I <= .0035 && w >= Z && w <= Q) {
      const P = H(u, e, x, y, [
        [2e-5, 8]
      ]);
      if (P && P.resultant >= Math.max(.06, L * .92)) {
        const U = q(l, a, e, P.period, y),
          j = q(l, a, e, P.period, P.origin);
        k = P.period, j >= U * .95 && (y = P.origin), L = P.resultant
      }
    }
  }
  // The spectral window is fixed in samples. Scale its calibrated onset
  // offset to the effective analysis rate, including low-rate input.
  const codecOffset = n.mp3 ? .0084 : 0;
  const D = .0313 * 22050 / s + codecOffset;
  const sections = tempoChangeSections(u, e);
  if (sections) {
    const grid = fitTempoStep(u, M, m, e, sections, D);
    if (grid) return {...grid, coarseBpm: Y(p)};
  }
  for (y += D, _ = _.map(w => w + D); 60 / k < Z;) k /= 2;
  for (; 60 / k > Q;) k *= 2;
  const A = 60 / k;
  {
    // Keep the established bar-scoring window on the detector's timebase.
    const barScoringOrigin = y - D + .0313 + codecOffset;
    const {
      k: w
    } = Ot(u, M, m, e, barScoringOrigin, k), x = Math.max(1, Math.round(s * .01));
    let I = 0;
    for (let S = 0; S < c.length; S += 7) {
      const $ = Math.abs(c[S]);
      $ > I && (I = $)
    }
    const P = Math.max(.004, I * .05);
    let U = 0;
    for (let S = 0; S + x <= c.length; S += x) {
      let $ = 0;
      for (let G = S; G < S + x; G++) $ += Math.abs(c[G]);
      if ($ / x > P) {
        U = S / s;
        break
      }
    }
    const j = 4 * k;
    let V = y + w * k;
    const J = U - k / 2;
    V += Math.max(0, Math.ceil((J - V) / j)) * j, y = V
  }
  const C = sections !== null || E == null && N.rmsMs > 35,
    F = a.reduce((w, x) => w + x, 0) / a.length > 0 ? Math.min(1, N.matched / _.length) : 0,
    T = Math.max(0, 1 - N.rmsMs / 40);
  return {
    bpm: Y(A),
    firstBeatSec: y,
    beats: _,
    variable: C,
    gridErrorMs: N.rmsMs,
    confidence: Math.min(1, F * T),
    coarseBpm: Y(p)
  }
}


function H(t, n, i, o, s = [
  [.003, 60],
  [15e-5, 30]
]) {
  const c = (m, h) => {
    let p = 0,
      d = 0,
      u = 0;
    for (let g = 0; g < t.length; g++) {
      let b = t[g];
      if (b <= 1e-6) continue;
      const N = (g / n - o) / m * 2 * Math.PI,
        _ = Math.cos(N),
        E = Math.sin(N);
      if (h != null) {
        const k = _ * Math.cos(h) + E * Math.sin(h);
        if (k <= 0) continue;
        b *= k * k
      }
      p += b * _, d += b * E, u += b
    }
    return u <= 0 ? {
      r: 0,
      arg: 0
    } : {
      r: Math.hypot(p, d) / u,
      arg: Math.atan2(d, p)
    }
  };
  let f = i,
    r = -1,
    e = 0;
  for (const [m, h] of s) {
    const p = f;
    for (let d = -h; d <= h; d++) {
      const u = p * (1 + m * d / h),
        {
          r: g,
          arg: b
        } = c(u, null);
      g > r && (r = g, f = u, e = b)
    }
  }
  if (r < .06) return null;
  const a = c(f, e);
  let M = (a.r > 0 ? a.arg : e) / (2 * Math.PI) * f;
  return M = M - Math.round(M / f) * f, {
    period: f,
    origin: o + M,
    resultant: r
  }
}


function tempoChangeSections(flux, framesPerSecond) {
  const span = Math.floor(flux.length * .4);
  if (span < framesPerSecond * 30) return null;
  function stableSection(section) {
    // Fit each section without constraining it to the whole-track estimate.
    // Sparse intros or breakdowns cannot establish a change by themselves.
    const {lag} = It(section, framesPerSecond);
    const beats = Bt(section, framesPerSecond, lag, kt(section, section, lag));
    if (beats.length < Math.max(16, section.length / lag * .5)) return null;
    const fit = Nt(beats);
    return fit.rmsMs <= 12 && fit.matched >= .8 * beats.length && fit.period > 0
      ? fit : null;
  }
  const first = stableSection(flux.subarray(0, span));
  const last = stableSection(flux.subarray(flux.length - span));
  if (!first || !last) return null;
  // Analysis can choose half or double time in different arrangements.
  const change = Math.min(...[.5, 1, 2].map(factor => Math.abs(first.period / (last.period * factor) - 1)));
  return change > .01 ? {first, last: {...last, origin: last.origin + (flux.length - span) / framesPerSecond}} : null;
}


function fitTempoStep(flux, mid, bands, fps, {first, last}, onsetOffset) {
  // Accept a single change between two nearby tempos. Half-time ambiguity,
  // unsupported transitions and ramps stay in manual grid mode.
  if ([first, last].some(fit => 60 / fit.period < Z || 60 / fit.period > Q)
      || Math.max(first.period, last.period) / Math.min(first.period, last.period) > 1.2) return null;
  let peak = 0;
  for (const value of flux) peak = Math.max(peak, value);
  const minimum = Math.max(1e-6, peak * .035);
  const project = ({origin, period}) => {
    const radius = Math.max(2, Math.round(Math.min(.026, period * .06) * fps));
    const times = [], strength = [], hits = [0];
    for (let beat = Math.ceil(-origin / period); ; ++beat) {
      const time = origin + beat * period, center = Math.round(time * fps);
      if (center >= flux.length) break;
      let maximum = 0;
      for (let i = Math.max(0, center - radius); i <= Math.min(flux.length - 1, center + radius); ++i)
        maximum = Math.max(maximum, flux[i]);
      times.push(time);
      strength.push(maximum);
      hits.push(hits.at(-1) + Number(maximum >= minimum));
    }
    return {times, strength, hits, matched: index => hits[index + 1] > hits[index]};
  };
  const early = project(first), late = project(last);
  const start = early.times.findIndex((_, i) => early.matched(i));
  const end = late.times.findLastIndex((_, i) => late.matched(i));
  if (start < 0 || end < 0) return null;
  const minimumPeriod = Math.min(first.period, last.period);
  const maximumPeriod = Math.max(first.period, last.period);
  const transitionTolerance = .03;
  let best = null, next = 0;
  for (let i = start + 15; i < early.times.length; ++i) {
    const left = early.times[i];
    while (next <= end && late.times[next] - left < minimumPeriod - transitionTolerance) ++next;
    if (!early.matched(i) || early.hits[i + 1] - early.hits[i - 7] < 7) continue;
    for (let j = next; j + 15 <= end && late.times[j] - left <= maximumPeriod + transitionTolerance; ++j) {
      const gap = late.times[j] - left;
      const error = Math.min(Math.abs(gap - first.period), Math.abs(gap - last.period));
      if (error > transitionTolerance || !late.matched(j) || late.hits[j + 8] - late.hits[j] < 7) continue;
      const before = i - start + 1, after = end - j + 1;
      const matchedBefore = early.hits[i + 1] - early.hits[start];
      const matchedAfter = late.hits[end + 1] - late.hits[j];
      if (matchedBefore / before < .88 || matchedAfter / after < .88) continue;
      const score = 2 * (matchedBefore + matchedAfter) - before - after - error / transitionTolerance;
      if (!best || score > best.score) best = {i, j, score, coverage: (matchedBefore + matchedAfter) / (before + after)};
    }
  }
  if (!best) return null;

  // A long unsupported interval can hide another tempo or a phase reset.
  // Leave the entire track manual in that case.
  const hasUnsupportedRun = (side, from, through) => {
    let missing = 0;
    for (let i = from; i <= through; ++i) {
      missing = side.matched(i) ? 0 : missing + 1;
      if (missing > 4) return true;
    }
    return false;
  };
  if (hasUnsupportedRun(early, start, best.i) || hasUnsupportedRun(late, best.j, end)) return null;
  const split = Math.round(early.times[best.i] * fps);
  const barScores = Array.from({length: 4}, () => []);
  for (let i = start; i <= best.i; ++i) barScores[(i - start) % 4].push(early.strength[i]);
  const medians = barScores.map((values, index) => {
    values.sort((a, b) => a - b);
    return {index, strength: values[Math.floor(values.length / 2)]};
  }).sort((a, b) => b.strength - a.strength);
  // Repeated strong four-beat accents anchor the opening when available.
  // Otherwise use the same bar scoring as the fixed-grid analyzer.
  const bar = barScores.every(values => values.length >= 8) && medians[0].strength > 1.35 * medians[1].strength
    ? medians[0].index
    : Ot(flux.subarray(0, split), mid.subarray(0, split), bands.subarray(0, split * R),
         fps, early.times[start], first.period).k;
  const beats = [...early.times.slice(start + bar, best.i + 1), ...late.times.slice(best.j, end + 1)]
    .map(time => time + onsetOffset);
  return {bpm: Y(60 / first.period), firstBeatSec: beats[0], beats, variable: true, qualifiedGrid: true,
          gridErrorMs: Math.max(first.rmsMs, last.rmsMs), confidence: best.coverage};
}


function tt() {
  return {
    bpm: 0,
    firstBeatSec: 0,
    beats: [],
    variable: !1,
    gridErrorMs: 0,
    confidence: 0,
    coarseBpm: 0
  }
}

const z = [40, 90, 170, 320, 600, 1200, 2400, 4800, 1e4],
  R = z.length - 1;


function xt(t, n, i, sampleRate = 22050) {
  const o = Math.max(0, Math.floor((t.length - n) / i)),
    s = n / 2,
    c = new Float32Array(o),
    f = new Float32Array(o),
    r = Math.max(2, Math.round(170 / (sampleRate / n))),
    e = new Float32Array(o),
    a = Math.max(2, Math.round(1500 / (sampleRate / n))),
    l = Math.min(s - 1, Math.round(4e3 / (sampleRate / n))),
    M = new Float32Array(o * R),
    m = new Int32Array(s);
  for (let y = 0; y < s; y++) {
    const L = y * (sampleRate / n);
    let D = -1;
    for (let A = 0; A < R; A++)
      if (L >= z[A] && L < z[A + 1]) {
        D = A;
        break
      } m[y] = D
  }
  const h = new Float32Array(n);
  for (let y = 0; y < n; y++) h[y] = .5 - .5 * Math.cos(2 * Math.PI * y / (n - 1));
  const p = new Float32Array(n),
    d = new Float32Array(n);
  let u = new Float32Array(s);
  const g = new Float32Array(s).fill(1e-4),
    b = .9985,
    N = .001;
  for (let y = 0; y < o; y++) {
    const L = y * i;
    for (let F = 0; F < n; F++) p[F] = t[L + F] * h[F], d[F] = 0;
    Pt(p, d);
    let D = 0,
      A = 0,
      B = 0;
    const C = new Float32Array(s),
      O = y * R;
    for (let F = 1; F < s; F++) {
      const T = Math.sqrt(p[F] * p[F] + d[F] * d[F]),
        w = m[F];
      w >= 0 && (M[O + w] += T), g[F] = Math.max(T, g[F] * b, N);
      const x = T / g[F];
      C[F] = x;
      const I = x - u[F];
      I > 0 && (D += I, F <= r && (A += I), F >= a && F <= l && (B += I))
    }
    c[y] = D, f[y] = A, e[y] = B, u = C
  }
  const _ = X(c, 32);
  for (let y = 0; y < o; y++) c[y] = Math.max(0, c[y] - _[y]);
  const E = X(f, 32);
  for (let y = 0; y < o; y++) f[y] = Math.max(0, f[y] - E[y]);
  const k = X(e, 32);
  for (let y = 0; y < o; y++) e[y] = Math.max(0, e[y] - k[y]);
  return {
    full: c,
    low: f,
    mid: e,
    bands: M
  }
}


function It(t, n) {
  const i = Math.floor(60 / Q * n),
    o = Math.min(Math.ceil(60 / Z * n), Math.floor(t.length / 4)),
    s = Math.min(4 * o, Math.floor(t.length / 2)),
    c = Math.max(2, Math.floor(i / 2)),
    f = new Float32Array(s + 1);
  for (let d = c; d <= s; d++) {
    let u = 0;
    const g = t.length - d;
    for (let b = 0; b < g; b++) u += t[b] * t[b + d];
    f[d] = u / g
  }
  let r = i,
    e = -1 / 0;
  for (let d = i; d <= o; d++) {
    let u = f[d];
    d * 2 <= s && (u += .5 * f[d * 2]), d * 4 <= s && (u += .25 * f[d * 4]);
    const g = Math.round(d / 2);
    g >= c && (u += .3 * f[g]);
    const b = 60 * n / d;
    u *= 1 + .06 * Math.exp(-((b - 128) ** 2) / (2 * 26 ** 2)), u > e && (e = u, r = d)
  }
  const a = f[r - 1] ?? f[r],
    l = f[r],
    M = f[r + 1] ?? f[r],
    m = a - 2 * l + M,
    h = m !== 0 ? .5 * (a - M) / m : 0,
    p = r + Math.max(-1, Math.min(1, h));
  return {
    lag: p,
    bpm: 60 * n / p
  }
}


function kt(t, n, i) {
  const o = Math.ceil(i);
  let s = 0;
  for (let e = 0; e < n.length; e++) s += n[e];
  const c = s > .001;
  let f = 0,
    r = -1 / 0;
  for (let e = 0; e < o; e++) {
    let a = 0;
    // Keep the estimated fractional period. Rounding each step accumulates
    // phase error across a whole song and can put every peak outside Bt's window.
    for (let l = e; l < t.length - 1; l += i) {
      const at = Math.floor(l), mix = l - at;
      const full = t[at] * (1 - mix) + t[at + 1] * mix;
      const low = n[at] * (1 - mix) + n[at + 1] * mix;
      a += c ? low + .25 * full : full;
    }
    a > r && (r = a, f = e)
  }
  return f
}


function q(t, n, i, o, s) {
  const c = (() => {
      let u = 0;
      for (let g = 0; g < t.length; g++) u += t[g];
      return u > .001 ? t : n
    })(),
    f = u => {
      let g = 0;
      for (let b = Math.max(0, u - 2); b <= Math.min(c.length - 1, u + 2); b++) c[b] > g && (g = c[b]);
      return g
    },
    r = [];
  let e = 0,
    a = 0;
  for (let u = 0;; u++) {
    const g = Math.round((s + u * o) * i),
      b = Math.round((s + (u + .5) * o) * i);
    if (b >= c.length) break;
    if (g >= 0) {
      const N = f(g);
      r.push(N), e += N, a += f(b)
    }
  }
  if (r.length < 8) return 0;
  const l = [...r].sort((u, g) => u - g),
    M = l[Math.floor(l.length / 2)] || 0,
    m = Math.max(1e-6, M * .25);
  let h = 0;
  for (const u of r) u >= m && h++;
  const p = h / r.length;
  return e / (e + a + 1e-9) * p
}


function Bt(t, n, i, o) {
  // Ignore near-zero spectral-flux remnants in silent sections. Treating those
  // as equally weighted beats spoils the robust fit and rejects accurate grids.
  let peak=0;for(const value of t)if(value>peak)peak=value;
  const minimum=peak*.01;
  const s = [],
    c = Math.max(1, Math.round(i * .18));
  for (let f = o; f < t.length; f += i) {
    const r = Math.round(f),
      e = Math.max(1, r - c),
      a = Math.min(t.length - 2, r + c);
    if (e >= a) continue;
    let l = -1,
      M = 0;
    for (let g = e; g <= a; g++) t[g] > M && t[g] >= t[g - 1] && t[g] >= t[g + 1] && (M = t[g], l = g);
    if (l < 0 || M < minimum) continue;
    const m = t[l - 1],
      h = t[l],
      p = t[l + 1],
      d = m - 2 * h + p,
      u = d !== 0 ? .5 * (m - p) / d : 0;
    s.push((l + Math.max(-1, Math.min(1, u))) / n)
  }
  return s
}


function Nt(t) {
  const n = [];
  for (let r = 1; r < t.length; r++) n.push(t[r] - t[r - 1]);
  n.sort((r, e) => r - e);
  let i = n[Math.floor(n.length / 2)] || .5,
    o = t.map(r => Math.round((r - t[0]) / i)),
    s = t.map(() => !0),
    c = t[0],
    f = 0;
  for (let r = 0; r < 2; r++) {
    let e = 0,
      a = 0,
      l = 0,
      M = 0,
      m = 0;
    for (let u = 0; u < t.length; u++) {
      if (!s[u]) continue;
      const g = o[u],
        b = t[u];
      e++, a += g, l += b, M += g * g, m += g * b
    }
    if (e < 4) break;
    const h = e * M - a * a;
    if (h === 0) break;
    i = (e * m - a * l) / h, c = (l - i * a) / e;
    let p = 0;
    const d = [];
    for (let u = 0; u < t.length; u++) {
      if (!s[u]) {
        d.push(0);
        continue
      }
      const g = t[u] - (c + i * o[u]);
      d.push(g), p += g * g
    }
    if (f = Math.sqrt(p / e), r === 0) {
      const u = f * 2.5;
      s = s.map((g, b) => g && Math.abs(d[b]) <= u), o = t.map(g => Math.round((g - c) / i))
    }
  }
  return {
    period: i,
    origin: c,
    rmsMs: f * 1e3,
    matched: s.filter(Boolean).length
  }
}


function Ot(t, n, i, o, s, c) {
  const f = Math.max(2, Math.round(o * .03)),
    r = t.length,
    e = (A, B) => {
      let C = 0;
      for (let O = Math.max(0, B - f); O <= Math.min(r - 1, B + f); O++) A[O] > C && (C = A[O]);
      return C
    },
    a = [],
    l = [],
    M = [];
  for (let A = 0;; A++) {
    const B = Math.round((s + A * c) * o);
    if (B >= r) break;
    if (B < 0) continue;
    a.push(e(t, B)), l.push(e(n, B));
    const C = Math.min(r, Math.round((s + (A + 1) * c) * o)),
      O = new Float32Array(R);
    let F = 0;
    for (let w = B; w < C; w++, F++) {
      const x = w * R;
      for (let I = 0; I < R; I++) O[I] += i[x + I]
    }
    let T = 0;
    for (let w = 0; w < R; w++) T += O[w];
    if (T > 0)
      for (let w = 0; w < R; w++) O[w] /= T;
    M.push(O)
  }
  const m = a.length;
  if (m < 8) return {
    k: 0,
    conf: 0
  };
  const h = new Float32Array(m);
  for (let A = 1; A < m; A++) {
    let B = 0;
    for (let C = 0; C < R; C++) {
      const O = M[A][C] - M[A - 1][C];
      O > 0 && (B += O)
    }
    h[A] = B
  }
  const p = (A, B) => {
      let C = 0,
        O = 0;
      for (let F = 0; F < m; F++) F % 4 === B && (C += A[F], O++);
      return O ? C / O : 0
    },
    d = [0, 1, 2, 3].map(A => p(a, A)),
    u = [0, 1, 2, 3].map(A => p(l, A)),
    g = [0, 1, 2, 3].map(A => p(h, A)),
    b = [0, 1, 2, 3].map(A => (u[(A + 1) % 4] + u[(A + 3) % 4]) / 2 - (u[A] + u[(A + 2) % 4]) / 2),
    N = A => {
      const B = (A[0] + A[1] + A[2] + A[3]) / 4;
      let C = 0;
      for (const T of A) C += (T - B) * (T - B);
      const O = Math.sqrt(C / 4),
        F = Math.max(B, 1e-9) * .001;
      return O <= F ? [0, 0, 0, 0] : A.map(T => (T - B) / O)
    },
    _ = N(g),
    E = N(b),
    k = N(d),
    y = [0, 1, 2, 3].map(A => 1 * _[A] + .8 * E[A] + .35 * k[A]);
  let L = 0;
  for (let A = 1; A < 4; A++) y[A] > y[L] && (L = A);
  const D = [...y].sort((A, B) => B - A);
  return {
    k: L,
    conf: Math.max(0, Math.min(1, (D[0] - D[1]) / 2))
  }
}


function Ct(t, n) {
  const i = Math.floor(t.length / n),
    o = new Float32Array(i),
    s = t.numberOfChannels;
  let strongest = null, strongestEnergy = 0;
  for (let c = 0; c < s; c++) {
    const f = t.getChannelData(c);
    let energy = 0;
    for (let r = 0; r < i; r++) {const value=f[r*n];o[r]+=value;energy+=value*value;}
    if (energy > strongestEnergy) {strongestEnergy=energy;strongest=f;}
  }
  if (s > 1)
    for (let c = 0; c < i; c++) o[c] /= s;
  // Opposite-polarity stereo can cancel in a mono sum even with strong music
  // in each channel. Use the strongest channel only for this analysis copy.
  if (s > 1 && strongest) {
    let mixedEnergy=0;for (const value of o) mixedEnergy+=value*value;
    if (mixedEnergy < strongestEnergy*.05) for(let r=0;r<i;r++)o[r]=strongest[r*n];
  }
  return o
}


function X(t, n) {
  const i = t.length,
    o = new Float32Array(i);
  let s = 0;
  for (let c = 0; c < i; c++) s += t[c], c >= n && (s -= t[c - n]), o[c] = s / Math.min(c + 1, n);
  return o
}


function Y(t) {
  return Math.round(t * 100) / 100
}


function Pt(t, n) {
  const i = t.length;
  for (let o = 1, s = 0; o < i; o++) {
    let c = i >> 1;
    for (; s & c; c >>= 1) s ^= c;
    if (s ^= c, o < s) {
      let f = t[o];
      t[o] = t[s], t[s] = f, f = n[o], n[o] = n[s], n[s] = f
    }
  }
  for (let o = 2; o <= i; o <<= 1) {
    const s = -2 * Math.PI / o,
      c = Math.cos(s),
      f = Math.sin(s);
    for (let r = 0; r < i; r += o) {
      let e = 1,
        a = 0;
      for (let l = 0; l < o / 2; l++) {
        const M = t[r + l],
          m = n[r + l],
          h = t[r + l + o / 2] * e - n[r + l + o / 2] * a,
          p = t[r + l + o / 2] * a + n[r + l + o / 2] * e;
        t[r + l] = M + h, n[r + l] = m + p, t[r + l + o / 2] = M - h, n[r + l + o / 2] = m - p;
        const d = e * c - a * f;
        a = e * f + a * c, e = d
      }
    }
  }
}


function Ut(t) {
  const n = new DataView(t);
  if (t.byteLength < 12) return null;
  const i = K(n, 0);
  if (i === "FORM") {
    const o = K(n, 8);
    if (o === "AIFF" || o === "AIFC") return Tt(n, o === "AIFC")
  }
  return i === "RIFF" && K(n, 8) === "WAVE" ? Lt(n) : null
}


function K(t, n) {
  return String.fromCharCode(t.getUint8(n), t.getUint8(n + 1), t.getUint8(n + 2), t.getUint8(n + 3))
}


function Et(t, n) {
  const i = t.getUint16(n, !1) & 32767,
    o = t.getUint32(n + 2, !1),
    s = t.getUint32(n + 6, !1);
  return i === 0 && o === 0 && s === 0 ? 0 : (o * 2 ** 32 + s) * 2 ** (i - 16383 - 63)
}


function et(t, n, i, o, s, c) {
  const f = s / 8,
    r = Math.floor(i / (f * o)),
    e = Array.from({
      length: o
    }, () => new Float32Array(r)),
    a = 1 / 2 ** (s - 1);
  for (let l = 0; l < r; l++)
    for (let M = 0; M < o; M++) {
      const m = n + (l * o + M) * f;
      let h = 0;
      if (s === 16) h = t.getInt16(m, c);
      else if (s === 24) h = c ? t.getUint8(m) | t.getUint8(m + 1) << 8 | t.getInt8(m + 2) << 16 : t.getInt8(m) << 16 | t.getUint8(m + 1) << 8 | t.getUint8(m + 2);
      else if (s === 32) h = t.getInt32(m, c);
      else if (s === 8) h = t.getInt8(m) << 8;
      else return [];
      e[M][l] = h * (s === 8 ? 1 / 32768 : a)
    }
  return e
}


function Tt(t, n) {
  let i = 0,
    o = 0,
    s = 0,
    c = !1,
    f = -1,
    r = 0,
    e = 12;
  for (; e + 8 <= t.byteLength;) {
    const l = K(t, e),
      M = t.getUint32(e + 4, !1),
      m = e + 8;
    if (l === "COMM") {
      if (i = t.getUint16(m, !1), o = t.getUint16(m + 6, !1), s = Et(t, m + 8), n && M >= 22) {
        const h = K(t, m + 18);
        if (h === "sowt") c = !0;
        else if (h !== "NONE") return null
      }
    } else if (l === "SSND") {
      const h = t.getUint32(m, !1);
      f = m + 8 + h, r = M - 8 - h
    }
    e = m + M + (M & 1)
  }
  if (!i || !o || !s || f < 0) return null;
  const a = et(t, f, Math.min(r, t.byteLength - f), i, o, c);
  return a.length ? {
    channels: a,
    rate: s
  } : null
}


function Lt(t) {
  let n = 0,
    i = 0,
    o = 0,
    s = 0,
    c = -1,
    f = 0,
    r = !1,
    e = 12;
  for (; e + 8 <= t.byteLength;) {
    const M = K(t, e),
      m = t.getUint32(e + 4, !0),
      h = e + 8;
    M === "fmt " ? (n = t.getUint16(h, !0), i = t.getUint16(h + 2, !0), o = t.getUint32(h + 4, !0), s = t.getUint16(h + 14, !0), n === 65534 && m >= 40 && (n = t.getUint16(h + 24, !0)), r = n === 3) : M === "data" && (c = h, f = m), e = h + m + (m & 1)
  }
  if (!i || !o || c < 0) return null;
  const a = Math.min(f, t.byteLength - c);
  if (r && s === 32) {
    const M = Math.floor(a / (4 * i)),
      m = Array.from({
        length: i
      }, () => new Float32Array(M));
    for (let h = 0; h < M; h++)
      for (let p = 0; p < i; p++) m[p][h] = t.getFloat32(c + (h * i + p) * 4, !0);
    return {
      channels: m,
      rate: o
    }
  }
  if (n !== 1) return null;
  const l = et(t, c, a, i, s, !0);
  return l.length ? {
    channels: l,
    rate: o
  } : null
}

const nt = (t, n) => ({
  sampleRate: t,
  length: n[0]?.length ?? 0,
  numberOfChannels: n.length,
  getChannelData: i => n[i]
});

self.onmessage = t => {
  const n = t.data;
  if (n) try {
    if (n.t === "detect") {
      const i = v(nt(n.rate, n.channels));
      self.postMessage({
        t: "key",
        id: n.id,
        result: i
      })
    } else if (n.t === "analyse") {
      const i = nt(n.rate, n.channels),
        o = {
          key: n.key ? v(i) : null,
          tempo: n.tempo ? wt(i, {
            mp3: n.mp3
          }) : null
        };
      self.postMessage({
        t: "analysis",
        id: n.id,
        result: o
      })
    } else if (n.t === "pcm") {
      const o = Ut(n.bytes) ?? {
        channels: [],
        rate: 0
      };
      self.postMessage({
        t: "pcm",
        id: n.id,
        result: o
      }, {
        transfer: o.channels.map(s => s.buffer)
      })
    }
  } catch (i) {
    self.postMessage({
      t: "error",
      id: n.id,
      message: String(i?.message ?? i)
    })
  }
};
// Locally computed analysis; no model download or service dependency.
// PCM lives in this worker. The UI sends bounded transferable chunks.
function syzygyWave(buffer, targetRate = 150) {
  const rate=buffer.sampleRate, step=Math.max(1,rate/targetRate), count=Math.floor(buffer.length/step);
  const result={rate:rate/step,all:new Float32Array(count),low:new Float32Array(count),mid:new Float32Array(count),high:new Float32Array(count)};
  function filter(type,freq,q){
    const w=2*Math.PI*Math.min(freq,rate*.49)/rate,c=Math.cos(w),a=Math.sin(w)/(2*q),d=1+a;
    const b=type==='low'?[(1-c)/2,1-c,(1-c)/2]:type==='high'?[(1+c)/2,-(1+c),(1+c)/2]:[a,0,-a];
    const b0=b[0]/d,b1=b[1]/d,b2=b[2]/d,a1=-2*c/d,a2=(1-a)/d;let x1=0,x2=0,y1=0,y2=0;
    return x=>{const y=b0*x+b1*x1+b2*x2-a1*y1-a2*y2;x2=x1;x1=x;y2=y1;y1=y;return Math.fround(y);};
  }
  const filters=[['low',200,.7],['mid',1200,.6],['high',4000,.7]].map(([name,f,q])=>[name,filter(name,f,q),filter(name,f,q)]);
  const channels=Array.from({length:buffer.numberOfChannels},(_,i)=>buffer.getChannelData(i));
  for(let i=0;i<count*step;i++){
    let mono=0;for(const channel of channels)mono+=channel[i];mono/=channels.length;const column=Math.floor(i/step);
    result.all[column]=Math.max(result.all[column],Math.abs(mono));
    for(const [name,f,g]of filters)result[name][column]=Math.max(result[name][column],Math.abs(g(f(mono))));
  }
  // Native CDJ three-band payload: use the established optimized painter on
  // both local and received analysis, rather than its legacy float fallback.
  result.threeBand=new Uint8Array(count*3);
  for(let i=0;i<count;i++)for(const [band,name]of ['low','mid','high'].entries())result.threeBand[i*3+band]=Math.min(127,Math.round(Math.sqrt(Math.min(1,result[name][i]))*114/.78));
  return result;
}
{
  const legacy=self.onmessage;let input=null;
  self.onmessage=async event=>{
    const n=event.data;if(!n?.t?.startsWith('syzygy-'))return legacy(event);
    try{
      if(n.t==='syzygy-begin'){
        if(input)throw Error('Analysis worker already has a job');
        if(!Number.isInteger(n.length)||n.length<1||n.length>192000*60*120||!Number.isFinite(n.rate)||n.rate<8000||n.rate>192000||!Number.isInteger(n.channels)||n.channels<1||n.channels>2)throw Error('Unsupported analysis dimensions');
        input={id:n.id,rate:n.rate,length:n.length,channels:Array.from({length:n.channels},()=>new Float32Array(n.length)),written:Array(n.channels).fill(0)};
      }else if(n.t==='syzygy-chunk'){
        if(input?.id!==n.id||!input.channels[n.channel]||n.offset!==input.written[n.channel]||n.offset+n.samples.length>input.length)throw Error('Invalid analysis chunk');
        input.channels[n.channel].set(n.samples,n.offset);input.written[n.channel]+=n.samples.length;
      }else if(n.t==='syzygy-run'){
        if(input?.id!==n.id||input.written.some(x=>x!==input.length))throw Error('Incomplete analysis PCM');
        const data=input;input=null;const buffer=nt(data.rate,data.channels);let result={};
        if(n.wave){self.postMessage({t:'syzygy-progress',id:n.id,stage:'waveform'});result.peaks=syzygyWave(buffer,n.waveRate);}
        if(n.tempo){self.postMessage({t:'syzygy-progress',id:n.id,stage:'beatgrid'});result.tempo=wt(buffer,{mp3:!!n.mp3});}
        if(n.key){self.postMessage({t:'syzygy-progress',id:n.id,stage:'key'});result.key=v(buffer);}
        self.postMessage({t:'syzygy-result',id:n.id,result},result.peaks?['all','low','mid','high','threeBand'].map(k=>result.peaks[k].buffer):[]);
      }
    }catch(error){input=null;self.postMessage({t:'syzygy-error',id:n.id,message:String(error?.message??error)});}
  };
}


