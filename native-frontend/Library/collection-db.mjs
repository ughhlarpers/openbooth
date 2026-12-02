var F = Object.defineProperty;
var c = (e, n) => F(e, "name", {
  value: n,
  configurable: !0
});
import {
  openSqlite as S
} from "./collection-sqlite.mjs";
import {
  decryptSqlcipher as R,
  decryptSqlcipherWithWal as B
} from "./collection-cipher.mjs";
const _ = "402fd482c38817c35ffa8ffb8c7d93143b749e7d315df7a81732a1ff43608497";

function w(e) {
  const n = String(e || "").replace(/\\/g, "/");
  return n.slice(n.lastIndexOf("/") + 1) || n
}
c(w, "basename");

function q(e) {
  const n = String(e || "").trim(),
    s = /^([A-Ga-g])\s*([#bâ™¯â™­]?)/.exec(n);
  if (!s) return n;
  const m = s[1].toUpperCase(),
    d = s[2] === "\u266F" ? "#" : s[2] === "\u266D" ? "b" : s[2],
    l = n.slice(s[0].length).trim().toLowerCase(),
    g = /^m(?!aj)/.test(l) || l === "min" || l === "minor" || l.includes("m") && !l.includes("maj");
  return `${m}${d}${g?"m":""}`
}
c(q, "normalizeKeyName");

function K(...e) {
  for (const n of e)
    if (typeof n == "string" && n.length >= 10 && /^\d{4}-\d{2}-\d{2}/.test(n)) return n.slice(0, 10);
  return ""
}
c(K, "ymd");
async function $(e, n = _) {
  const s = await R(e, n);
  return h(S(s))
}
c($, "readMasterDb");
async function G(e, n, s = _) {
  const {
    image: m,
    wal: d
  } = await B(e, n, s);
  return {
    ...h(S(m)),
    wal: d
  }
}
c(G, "readMasterDbWithWal");

function L(e) {
  return h(S(e))
}
c(L, "readPlainMasterDb");

function h(e) {
  const n = c((t, o = "Name") => {
      const r = new Map;
      if (!e.has(t)) return r;
      for (const a of e.all(t)) a.rb_local_deleted || r.set(String(a.ID), a[o] ?? "");
      return r
    }, "nameById"),
    s = n("djmdArtist"),
    m = n("djmdAlbum"),
    d = n("djmdGenre"),
    l = n("djmdKey", "ScaleName"),
    g = e.has("djmdContent") ? e.all("djmdContent") : [],
    x = {
      1: 0,
      2: 1,
      3: 2,
      5: 3,
      6: 4,
      7: 5,
      8: 6,
      9: 7
    },
    u = new Map;
  if (e.has("djmdCue")) {
    for (const t of e.all("djmdCue")) {
      if (t.rb_local_deleted) continue;
      const o = Number(t.Kind),
        r = o === 0 ? -1 : x[o];
      if (r === void 0) continue;
      const a = Number(t.InMsec);
      if (!Number.isFinite(a) || a < 0) continue;
      const i = {
          slot: r,
          inMs: a
        },
        b = Number(t.OutMsec);
      Number.isFinite(b) && b > a && (i.outMs = b), typeof t.Comment == "string" && t.Comment && (i.comment = t.Comment);
      const I = Number(t.ColorTableIndex);
      t.ColorTableIndex != null && Number.isFinite(I) && I > 0 && (i.colorCode = I);
      const C = String(t.ContentID),
        j = u.get(C);
      j ? j.push(i) : u.set(C, [i])
    }
    for (const t of u.values()) t.sort((o, r) => o.inMs - r.inMs)
  }
  let N = 0;
  const y = [],
    D = new Map;
  let p = 1;
  for (const t of g) {
    if (t.rb_local_deleted) {
      N++;
      continue
    }
    const o = typeof t.FolderPath == "string" ? t.FolderPath : "",
      r = Number(t.Rating) || 0,
      a = q(l.get(String(t.KeyID)) || ""),
      i = String(t.ID);
    D.set(i, p), y.push({
      id: p,
      contentId: i,
      artworkId: 0,
      title: typeof t.Title == "string" && t.Title || w(o) || `track ${i}`,
      artist: s.get(String(t.ArtistID)) || "",
      genre: d.get(String(t.GenreID)) || "",
      bpm: (Number(t.BPM) || 0) / 100,
      keyId: 0,
      key: a,
      albumId: 0,
      album: m.get(String(t.AlbumID)) || "",
      durationSec: Number(t.Length) || 0,
      sampleRate: Number(t.SampleRate) || 0,
      trackNumber: Number(t.TrackNo) || 0,
      rating: r > 5 ? Math.round(r / 51) : r,
      year: Number(t.ReleaseYear) || 0,
      analyzePath: typeof t.AnalysisDataPath == "string" ? t.AnalysisDataPath : "",
      filePath: o,
      filename: w(o),
      imagePath: typeof t.ImagePath == "string" ? t.ImagePath : "",
      dateAdded: K(t.DateCreated, t.created_at, t.StockDate),
      fileSize: Number(t.FileSize) || 0,
      cues: u.get(i) ?? []
    }), p++
  }
  const P = (e.has("djmdPlaylist") ? e.all("djmdPlaylist") : []).filter(t => !t.rb_local_deleted),
    f = new Map;
  let A = 1;
  for (const t of P) f.set(String(t.ID), A++);
  const M = P.map(t => ({
      id: f.get(String(t.ID)),
      contentId: String(t.ID),
      parentId: String(t.ParentID) === "root" ? 0 : f.get(String(t.ParentID)) || 0,
      seq: Number(t.Seq) || 0,
      name: typeof t.Name == "string" ? t.Name : "",
      isFolder: Number(t.Attribute) === 1
    })),
    k = [],
    T = e.has("djmdSongPlaylist") ? e.all("djmdSongPlaylist") : [];
  for (const t of T) {
    if (t.rb_local_deleted) continue;
    const o = f.get(String(t.PlaylistID)),
      r = D.get(String(t.ContentID));
    !o || !r || k.push({
      playlistId: o,
      trackId: r,
      entryIndex: Number(t.TrackNo) || 0
    })
  }
  return {
    cueTablePresent: e.has("djmdCue"),
    tracks: y,
    playlists: M,
    entries: k,
    stats: {
      tracks: y.length,
      playlists: M.length,
      deletedTracks: N
    }
  }
}
c(h, "mapMasterDb");
export {
  _ as RB6_MASTER_KEY, h as mapMasterDb, $ as readMasterDb, G as readMasterDbWithWal, L as readPlainMasterDb
};
