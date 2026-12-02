"""Generate a plain SQLite rekordbox-style collection for library profiling.

Test-only fixture. The database is a normal SQLite file with the tables the
existing collection reader already understands. No personal collection or
encrypted file is touched.
"""
import argparse, sqlite3, pathlib


def create(path, tracks, playlists, entries_per_playlist):
    path = pathlib.Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.exists():
        path.unlink()
    db = sqlite3.connect(str(path))
    db.executescript('''
        CREATE TABLE djmdArtist (ID TEXT, Name TEXT, rb_local_deleted INTEGER);
        CREATE TABLE djmdAlbum (ID TEXT, Name TEXT, rb_local_deleted INTEGER);
        CREATE TABLE djmdGenre (ID TEXT, Name TEXT, rb_local_deleted INTEGER);
        CREATE TABLE djmdKey (ID TEXT, ScaleName TEXT, rb_local_deleted INTEGER);
        CREATE TABLE djmdContent (ID TEXT, Title TEXT, ArtistID TEXT, AlbumID TEXT,
            GenreID TEXT, KeyID TEXT, FolderPath TEXT, AnalysisDataPath TEXT,
            BPM INTEGER, Length INTEGER, rb_local_deleted INTEGER);
        CREATE TABLE djmdPlaylist (ID TEXT, ParentID TEXT, Name TEXT, Seq INTEGER,
            Attribute INTEGER, rb_local_deleted INTEGER);
        CREATE TABLE djmdSongPlaylist (ID TEXT, PlaylistID TEXT, ContentID TEXT,
            TrackNo INTEGER, rb_local_deleted INTEGER);
    ''')
    db.executemany('INSERT INTO djmdArtist VALUES (?,?,0)',
                   [(f'artist-{i}', f'Artist {i:03d}') for i in range(500)])
    db.executemany('INSERT INTO djmdAlbum VALUES (?,?,0)', [('album', 'Test album')])
    db.executemany('INSERT INTO djmdGenre VALUES (?,?,0)', [('genre', 'Test genre')])
    db.executemany('INSERT INTO djmdKey VALUES (?,?,0)', [('key', 'Am')])
    db.executemany('INSERT INTO djmdContent VALUES (?,?,?,?,?,?,?,?,?,?,0)', [
        (f'content-{i+1:06d}', f'Track {i+1:06d}', f'artist-{i%500}', 'album', 'genre',
         'key', '', '', 120 + i % 40, 30 * 24000)
        for i in range(tracks)
    ])
    db.executemany('INSERT INTO djmdPlaylist VALUES (?,?,?,?,?,0)', [
        ('folder', 'root', 'Folder', 1, 1),
        *[(f'list-{p+1:03d}', 'folder', f'Playlist {p+1:03d}', p + 1, 0)
          for p in range(playlists)],
    ])
    rows = []
    for p in range(playlists):
        for e in range(entries_per_playlist):
            track = (p * 257 + e * 97) % tracks + 1
            rows.append((f'entry-{p+1:03d}-{e:04d}', f'list-{p+1:03d}',
                         f'content-{track:06d}', e + 1))
    db.executemany('INSERT INTO djmdSongPlaylist VALUES (?,?,?,?,0)', rows)
    db.commit()
    db.close()
    return path


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--out', type=pathlib.Path, required=True)
    ap.add_argument('--tracks', type=int, default=50000)
    ap.add_argument('--playlists', type=int, default=128)
    ap.add_argument('--entries', type=int, default=256)
    a = ap.parse_args()
    print(create(a.out, a.tracks, a.playlists, a.entries))


if __name__ == '__main__':
    main()
