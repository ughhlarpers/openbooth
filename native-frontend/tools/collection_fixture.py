"""Small independent SQLite-format fixture writer with reserved cipher bytes.

Only test-owned files are written. Python's SQLite reader can validate the plain
images; encryption is performed separately by the test-only Node helper.
"""
import struct
from pathlib import Path

PAGE = 4096
RESERVE = 80


def varint(n):
    parts = [n & 127]
    while n >> 7:
        n >>= 7
        parts.insert(0, (n & 127) | 128)
    return bytes(parts)


def record(values):
    types, payload = [], bytearray()
    for value in values:
        if value is None:
            types.append(0)
        elif isinstance(value, int):
            if value in (0, 1):
                types.append(8 + value)
            else:
                types.append(4)
                payload.extend(struct.pack('>i', value))
        else:
            encoded = str(value).encode('utf-8')
            types.append(13 + 2 * len(encoded))
            payload.extend(encoded)
    serial = b''.join(varint(n) for n in types)
    size = len(serial) + 1
    while len(serial) + len(varint(size)) != size:
        size = len(serial) + len(varint(size))
    return varint(size) + serial + payload


def leaf(rows, first=False):
    page = bytearray(PAGE)
    start, end = (100 if first else 0), PAGE - RESERVE
    pointers = []
    for rowid, row in enumerate(rows, 1):
        body = record(row)
        cell = varint(len(body)) + varint(rowid) + body
        end -= len(cell)
        if end <= start + 8 + 2 * len(rows):
            raise ValueError('Fixture leaf overflow')
        page[end:end + len(cell)] = cell
        pointers.append(end)
    struct.pack_into('>BHHHB', page, start, 13, 0, len(rows), end, 0)
    for i, pointer in enumerate(pointers):
        struct.pack_into('>H', page, start + 8 + 2 * i, pointer)
    return page


def image(audio, title='Prepared collection track', reverse=False, cue=True, analysis='/ANLZ/track.DAT', deleted=False):
    tracks = [
        ['alpha', title, 'artist', 'album', 'genre', 'key', str(audio), analysis, 12000, 40, int(deleted)],
        ['beta', 'Unprepared collection track', 'artist', 'album', 'genre', 'key', str(audio), '', 0, 40, 0],
    ]
    if reverse:
        tracks.reverse()
    tables = [
        ('djmdArtist', 'ID TEXT,Name TEXT,rb_local_deleted INTEGER', [['artist', 'Test DJ', 0]]),
        ('djmdAlbum', 'ID TEXT,Name TEXT,rb_local_deleted INTEGER', [['album', 'Test album', 0]]),
        ('djmdGenre', 'ID TEXT,Name TEXT,rb_local_deleted INTEGER', [['genre', 'Test genre', 0]]),
        ('djmdKey', 'ID TEXT,ScaleName TEXT,rb_local_deleted INTEGER', [['key', 'Am', 0]]),
        ('djmdContent', 'ID TEXT,Title TEXT,ArtistID TEXT,AlbumID TEXT,GenreID TEXT,KeyID TEXT,FolderPath TEXT,AnalysisDataPath TEXT,BPM INTEGER,Length INTEGER,rb_local_deleted INTEGER', tracks),
        ('djmdCue', 'ID TEXT,ContentID TEXT,Kind INTEGER,InMsec INTEGER,OutMsec INTEGER,Comment TEXT,ColorTableIndex INTEGER,rb_local_deleted INTEGER', [['cue1', 'alpha', 1, 1000, 0, 'DB cue', 1, 0], ['cue2', 'alpha', 2, 2000, 4000, 'DB loop', 19, 0]] if cue else []),
        ('djmdPlaylist', 'ID TEXT,ParentID TEXT,Name TEXT,Seq INTEGER,Attribute INTEGER,rb_local_deleted INTEGER', [['folder', 'root', 'Folder', 1, 1, 0], ['list', 'folder', 'Ordered list', 1, 0, 0]]),
        ('djmdSongPlaylist', 'ID TEXT,PlaylistID TEXT,ContentID TEXT,TrackNo INTEGER,rb_local_deleted INTEGER', [['entry1', 'list', 'alpha', 2, 0], ['entry2', 'list', 'beta', 1, 0]]),
    ]
    schema = [['table', name, name, i + 2, f'CREATE TABLE {name} ({columns})'] for i, (name, columns, rows) in enumerate(tables)]
    pages = [leaf(schema, True)] + [leaf(rows) for name, columns, rows in tables]
    header = pages[0]
    header[:16] = b'SQLite format 3\0'
    struct.pack_into('>H', header, 16, PAGE)
    header[18:24] = bytes([1, 1, RESERVE, 64, 32, 32])
    for offset, value in [(24, 1), (28, len(pages)), (40, 1), (44, 4), (56, 1), (92, 1), (96, 3040001)]:
        struct.pack_into('>I', header, offset, value)
    return b''.join(pages)


def write_fixture(directory, audio):
    directory = Path(directory)
    directory.mkdir(parents=True, exist_ok=True)
    db = directory / 'master.db'
    db.write_bytes(image(audio))
    beats = b''.join(struct.pack('>HHI', i % 4 + 1, 12000, i * 500) for i in range(80))
    qtz = b'PQTZ' + struct.pack('>IIIII', 24, 24 + len(beats), 0, 0, 80) + beats
    bands = bytes([30, 60, 90]) * 6000
    wave = b'PWV7' + struct.pack('>IIII', 20, 20 + len(bands), 3, 6000) + bands
    analysis = directory / 'share/ANLZ/track.DAT'
    analysis.parent.mkdir(parents=True, exist_ok=True)
    analysis.write_bytes(b'PMAI' + struct.pack('>II', 12, 12 + len(qtz) + len(wave)) + qtz + wave)
    return db
