"""Verify native OneLibrary loading with SQLite and independently generated SQLCipher files."""
import argparse
import array
import base64
from contextlib import closing
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import sqlite3
import struct
import subprocess
import sys
import wave

from collection_fixture import write_fixture

parser = argparse.ArgumentParser()
parser.add_argument('--exe', type=Path, required=True)
parser.add_argument('--out', type=Path, required=True)
parser.add_argument('--cipher-tools', type=Path,
                    help='Test-only install of sqlcipher3-wheels')
parser.add_argument('--plain-only', action='store_true', help='Exercise the SQLite export without the SQLCipher fixture dependency')
parser.add_argument('--collection', action='store_true', help='Also load a generated encrypted collection in the desktop')
args = parser.parse_args()
if args.plain_only == bool(args.cipher_tools):
    parser.error('Use --plain-only or supply --cipher-tools for all export cases')
exe, out = args.exe.resolve(strict=True), args.out.resolve()
out.mkdir(parents=True, exist_ok=False)
if args.cipher_tools:
    sys.path.insert(0, str(args.cipher_tools.resolve(strict=True)))
    import sqlcipher3

key = 'r8gddnr4k847830ar6cqzbkk0el6qytmb3trbbx805jm74vez64i5o8fnrqryqls'
checks = {}
profile = {**os.environ, 'SYZYGY_NATIVE_PREVIEW_HOME': str(out / 'profile')}
windows = sys.platform == 'win32'
runtime = exe.parent.parent / 'Resources' if sys.platform == 'darwin' else exe.parent
node = exe.with_name('node.exe' if windows else 'node')
adapter = [node, runtime / 'usb-library.mjs']
track_id = 9007199254740993


def run(command, failure=None):
    proc = subprocess.run([str(x) for x in command], env=profile, timeout=55,
                          capture_output=True, text=True, encoding='utf-8',
                          creationflags=subprocess.CREATE_NO_WINDOW if windows else 0)
    if failure is None:
        assert proc.returncode == 0, (proc.returncode, proc.stdout, proc.stderr)
    else:
        assert proc.returncode != 0 and failure in proc.stderr, proc.stderr


def read(name):
    return json.loads((out / name).read_text(encoding='utf-8'))


def catalogue(root, label):
    run([*adapter, 'catalog', root, out / (label + '.json')])
    return read(label + '.json')


def stamp(root):
    return {f.relative_to(root).as_posix(): (hashlib.sha256(f.read_bytes()).hexdigest(),
                                            f.stat().st_mtime_ns)
            for f in root.rglob('*') if f.is_file()}


def fixture(root, encrypted, journal):
    library = root / 'PIONEER/rekordbox'
    library.mkdir(parents=True)
    audio = root / 'Contents/tone.wav'
    audio.parent.mkdir()
    frames = array.array('h')
    for i in range(40 * 24000):
        sample = int(10000 * math.sin(2 * math.pi * 220 * i / 24000))
        frames.extend((sample, sample))
    with wave.open(str(audio), 'wb') as f:
        f.setparams((2, 2, 24000, 0, 'NONE', 'not compressed'))
        f.writeframes(frames.tobytes())
    reference = write_fixture(out / 'analysis-fixture', audio).parent / 'share/ANLZ/track.DAT'
    # Add a hot cue at 1.5 s through the exported analysis data path.
    original = reference.read_bytes()
    entry = b'PCP2' + struct.pack('>III BBH II', 12, 48, 1, 1, 0, 0, 1500, 0xffffffff)
    entry += bytes(12) + struct.pack('>I4B', 0, 1, 10, 180, 210)
    assert len(entry) == 48
    cue = b'PCO2' + struct.pack('>IIIHH', 20, 20 + len(entry), 1, 1, 0) + entry
    analysis = root / 'PIONEER/USBANLZ/track.DAT'
    analysis.parent.mkdir()
    analysis.write_bytes(original[:8] + struct.pack('>I', len(original) + len(cue)) + original[12:] + cue)

    db = (sqlcipher3 if encrypted else sqlite3).connect(str(library / 'exportLibrary.db'))
    if encrypted:
        db.execute("PRAGMA key='%s'" % key)
        assert db.execute('PRAGMA cipher_version').fetchone()[0].startswith('4.')
    db.executescript("""
        CREATE TABLE content(content_id integer primary key, title varchar, bpmx100 integer,
          path varchar, analysisDataFilePath varchar, artist_id_artist integer, key_id integer);
        CREATE TABLE artist(artist_id integer primary key, name varchar);
        CREATE TABLE key(key_id integer primary key, name varchar);
        CREATE TABLE playlist(playlist_id integer primary key, playlist_id_parent integer,
          name varchar, attribute integer, sequenceNo integer);
        CREATE TABLE playlist_content(playlist_id integer, content_id integer, sequenceNo integer);
        INSERT INTO artist VALUES(7,'Test DJ');
        INSERT INTO key VALUES(4,'Am');
        INSERT INTO playlist VALUES(10,0,'Folder',1,1),(11,10,'Ordered tracks',0,1);
    """)
    db.execute('INSERT INTO content VALUES(?,?,?,?,?,?,?)', (track_id, 'Prepared USB Track', 12000,
               '/Contents/tone.wav', '/PIONEER/USBANLZ/track.DAT', 7, 4))
    db.execute('INSERT INTO playlist_content VALUES(11,?,2)', (track_id,))
    db.commit()
    if journal:
        assert db.execute('PRAGMA journal_mode=WAL').fetchone()[0].lower() == 'wal'
        db.execute('PRAGMA wal_autocheckpoint=0')
        (audio.parent / 'wal.wav').write_bytes(audio.read_bytes())
        db.execute("INSERT INTO content VALUES(22,'WAL track',0,'/Contents/wal.wav','',7,4)")
        db.execute('INSERT INTO playlist_content VALUES(11,22,1)')
        db.commit()
        assert (library / 'exportLibrary.db-wal').stat().st_size > 32
    if encrypted:
        assert db.execute('PRAGMA cipher_integrity_check').fetchall() == []
    return db, audio


def verify_case(label, encrypted, journal):
    root = out / label
    db, audio = fixture(root, encrypted, journal)
    try:
        before = stamp(root)
        catalog = catalogue(root, label)
        assert catalog['sourceKind'] == 'onelibrary'
        assert len(catalog['tracks']) == (2 if journal else 1)
        track = next(x for x in catalog['tracks'] if x['title'] == 'Prepared USB Track')
        assert track['contentId'] == 'onelibrary:' + str(track_id)
        assert (track['artist'], track['key'], track['bpm']) == ('Test DJ', 'Am', 120)
        assert [p['isFolder'] for p in catalog['playlists']] == [True, False]
        assert catalog['playlists'][1]['parentId'] == catalog['playlists'][0]['id']
        assert [row['entryIndex'] for row in catalog['entries']] == ([1, 2] if journal else [2])
        prepared = out / (label + '-prepared.json')
        run([*adapter, 'track', root, track['contentId'], prepared])
        parsed = json.loads(prepared.read_text(encoding='utf-8'))
        assert parsed['prepared'] and parsed['bpm'] == 120 and len(parsed['beats']) == 80
        assert parsed['hotCues'][0]['timeSec'] == 1.5 and parsed['threeBand']
        if journal:
            run([*adapter, 'track-file', root, audio, out / (label + '-file.json')])
            assert read(label + '-file.json')['audio'] == str(audio) and read(label + '-file.json')['prepared']
        assert stamp(root) == before
        checks[label] = dict(catalogue=True, committedWal=journal, prepared=True, readOnly=True)
    finally:
        db.close()
    return root, track


verify_case('plain', False, False)
root, track = verify_case('plain-wal', False, True)
if args.cipher_tools:
    verify_case('encrypted', True, False)
    root, track = verify_case('encrypted-wal', True, True)
before = stamp(root)
run([*adapter, 'track', root, 'onelibrary:999999', out / 'missing.json'],
    'Track is no longer in this USB export')
assert stamp(root) == before
checks['missing-stable-id'] = True


def native_render(source, track_id, expected_cues, label, expected_tracks=2):
    run([exe, '--usb-render', out / (label + '.png'), source, track_id])
    report = read(label + '.json')
    assert report['status'] == 'PASS' and report['prepared'] and report['nativeFileRender'], report
    assert not report['analysisWorkerInvoked'] and not report['audioDeviceOpened']
    assert report['hotCues'] == expected_cues and report['tracks'] == expected_tracks and report['playlistOrder']
    pcm = array.array('f')
    pcm.frombytes((out / (label + '.f32')).read_bytes())
    rms = math.sqrt(sum(x*x for x in pcm) / len(pcm))
    assert len(pcm) == 48000 * 8 * 2 and math.isfinite(rms) and rms > 0.01
    return dict(frames=len(pcm)//2, rms=rms, hotCues=expected_cues, readOnly=True)


checks['native-usb-drag-render'] = native_render(root, track['id'], 1, 'one')
assert stamp(root) == before

wave_missing = out / 'prepared-without-wave'
shutil.copytree(root, wave_missing)
analysis = wave_missing / 'PIONEER/USBANLZ/track.DAT'
data = analysis.read_bytes()
wave_offset = 12 + struct.unpack_from('>I', data, 20)[0]
assert data[wave_offset:wave_offset + 4] == b'PWV7'
wave_end = wave_offset + struct.unpack_from('>I', data, wave_offset + 8)[0]
data = data[:wave_offset] + data[wave_end:]
analysis.write_bytes(data[:8] + struct.pack('>I', len(data)) + data[12:])
wave_missing_before = stamp(wave_missing)
run([*adapter, 'track', wave_missing, track['contentId'], out / 'grid-only-preparation.json'])
grid_only = read('grid-only-preparation.json')
assert grid_only['prepared'] and grid_only['bpm'] == 120 and not grid_only['threeBand'] and not grid_only['rgb']
assert grid_only['hotCues'][0]['timeSec'] == 1.5

# Analyze the identical audio as a standalone file, then take the USB path.
standalone = out / 'standalone-tone.wav'
shutil.copyfile(wave_missing / 'Contents/tone.wav', standalone)
run([exe, '--capture', out / 'standalone-tone.png', standalone])
seed_report = read('standalone-tone.json')
assert seed_report['analysisWorkerInvoked'] and not seed_report['cacheHit'] and seed_report['gridBpm'] != 120
cache = out / 'profile/SyzygyNativePreview/analysis-v1-r6'
identity = hashlib.sha256(standalone.read_bytes()).hexdigest()
full_cache = cache / f'{identity}.json'
cached_bytes = full_cache.read_bytes()
cached_wave = base64.b64decode(json.loads(cached_bytes)['threeBand'], validate=True)
run([exe, '--usb-capture', out / 'grid-only-cached.png', wave_missing, track['id']])
cached_usb = read('grid-only-cached.json')
assert cached_usb['status'] == 'PASS' and cached_usb['analysisCacheHit'] and not cached_usb['analysisWorkerInvoked'], cached_usb
assert cached_usb['prepared'] and cached_usb['bpm'] == 120 and cached_usb['hotCues'] == 1
assert cached_usb['key'] == grid_only['key'] and cached_usb['bandsSha256'] == hashlib.sha256(cached_wave).hexdigest()
assert full_cache.read_bytes() == cached_bytes and not (cache / f'{identity}.wave.json').exists()
assert stamp(wave_missing) == wave_missing_before
checks['prepared-grid-reuses-full-cache-wave'] = dict(bpm=120, hotCues=1, cacheHit=True, usbReadOnly=True)

def duplicate_beat(path):
    data = bytearray(path.read_bytes())
    assert data[12:16] == b'PQTZ'
    first = 12 + 24
    # Give the second beat a different tempo so it becomes an explicit
    # variable grid, but place it on the first beat's timestamp.
    struct.pack_into('>HI', data, first + 8 + 2, 12100, 0)
    path.write_bytes(data)


unusable = out / 'unusable-grid'
shutil.copytree(root, unusable)
analysis = unusable / 'PIONEER/USBANLZ/track.DAT'
duplicate_beat(analysis)
audio = unusable / 'Contents/tone.wav'
rate = 8000
pulse = []
for i in range(rate):
    phase = (i / rate - .125) % .5
    value = int(.6 * math.exp(-50 * phase) * math.sin(2 * math.pi * 440 * i / rate) * 32767)
    pulse.extend((value, value))
with wave.open(str(audio), 'wb') as f:
    f.setparams((2, 2, rate, 40 * rate, 'NONE', 'not compressed'))
    f.writeframes(array.array('h', pulse).tobytes() * 40)
unusable_before = stamp(unusable)
run([*adapter, 'track', unusable, track['contentId'], out / 'unusable-usb-preparation.json'])
unusable_metadata = read('unusable-usb-preparation.json')
assert not unusable_metadata['prepared'] and unusable_metadata['beats'] == [], unusable_metadata
assert unusable_metadata['hotCues'][0]['timeSec'] == 1.5
imported_bands = base64.b64decode(unusable_metadata['threeBand'], validate=True)
assert imported_bands
imported_hash = hashlib.sha256(imported_bands).hexdigest()

run([exe, '--usb-render', out / 'unusable-grid-render.png', unusable, track['id']])
fallback = read('unusable-grid-render.json')
assert (fallback['status'] == 'PASS' and fallback['nativeFileRender'] and
        fallback['analysisWorkerInvoked'] and not fallback['prepared'] and
        abs(fallback['bpm'] - 120) < .01 and fallback['hotCues'] == 1), fallback
assert fallback.get('bandsSha256') == imported_hash, 'Timing fallback replaced the imported waveform'
assert fallback['key'] == unusable_metadata['key']
analysis_cache = out / 'profile/SyzygyNativePreview/analysis-v1-r6'
audio_identity = hashlib.sha256(audio.read_bytes()).hexdigest()
timing_cache = json.loads((analysis_cache / f'{audio_identity}.timing.json').read_text(encoding='utf-8'))
assert timing_cache['threeBand'] == '' and abs(timing_cache['bpm'] - 120) < .01
run([exe, '--usb-capture', out / 'unusable-grid-reload.png', unusable, track['id']])
reloaded = read('unusable-grid-reload.json')
assert reloaded['status'] == 'PASS' and reloaded['analysisCacheHit'] and not reloaded['analysisWorkerInvoked']
assert reloaded['bandsSha256'] == imported_hash and reloaded['key'] == fallback['key']
assert stamp(unusable) == unusable_before

collection_db = write_fixture(out / 'unusable-grid-collection', audio)
duplicate_beat(collection_db.parent / 'share/ANLZ/track.DAT')
collection_stamp = stamp(collection_db.parent)
run([node, runtime / 'collection-library.mjs', 'track', collection_db, 'alpha', out / 'unusable-collection-preparation.json'])
collection_preparation = read('unusable-collection-preparation.json')
assert not collection_preparation['prepared'] and collection_preparation['beats'] == [], collection_preparation
assert len(collection_preparation['hotCues']) == 2 and stamp(collection_db.parent) == collection_stamp
checks['unusable-grid-native-fallback'] = dict(bpm=fallback['bpm'], hotCues=fallback['hotCues'],
                                               nativeFileRender=True, collectionReadOnly=True, usbReadOnly=True,
                                               waveformSha256=imported_hash, usedTimingCache=True)

if args.collection:
    database = write_fixture(out / 'desktop-collection', root / 'Contents/tone.wav')
    encrypted = database.with_name('encrypted.db')
    fixture_tool = Path(__file__).resolve().with_name('collection-encrypt-fixture.mjs')
    run([node, fixture_tool, database, encrypted])
    collection_before = stamp(database.parent)
    run([node, runtime / 'collection-library.mjs', 'catalog', encrypted, out / 'collection.json'])
    collection_catalogue = read('collection.json')
    assert collection_catalogue['sourceKind'] == 'collection' and len(collection_catalogue['playlists']) == 2
    prepared = next(row for row in collection_catalogue['tracks'] if row['contentId'] == 'alpha')
    checks['native-collection-drag-render'] = native_render(encrypted, prepared['id'], 2, 'collection-render')
    assert stamp(database.parent) == collection_before and stamp(root) == before

def write_legacy_export(file, audio='/Contents/tone.wav', title='Legacy selection'):
    # A single generated legacy track uses ID 1. The OneLibrary export
    # assigns that row ID to a different track in this same fixture directory.
    page = 4096
    pdb = bytearray(4 * page)
    struct.pack_into('<III', pdb, 4, page, 3, 4)
    for number, table in enumerate((0, 7, 8), start=1):
        struct.pack_into('<IIII', pdb, 28 + (number - 1) * 16, table, 0, number, number)
        struct.pack_into('<I', pdb, number * page + 8, table)
        pdb[number * page + 24] = 1
        struct.pack_into('<H', pdb, (number + 1) * page - 4, 1)
    row = page + 40
    struct.pack_into('<H', pdb, row, 36)
    struct.pack_into('<I', pdb, row + 72, 1)
    offset = 136
    for field in range(21):
        struct.pack_into('<H', pdb, row + 94 + 2 * field, offset)
        value = {14: '/PIONEER/USBANLZ/track.DAT', 17: title,
                 19: audio.rsplit('/', 1)[-1], 20: audio}.get(field, '').encode()
        pdb[row + offset] = 2 * (len(value) + 1) + 1
        pdb[row + offset + 1:row + offset + 1 + len(value)] = value
        offset += 1 + len(value)
    name = b'Legacy playlist'
    struct.pack_into('<IIIII', pdb, 2 * page + 40, 0, 0, 0, 41, 0)
    pdb[2 * page + 60:2 * page + 61 + len(name)] = bytes([2 * (len(name) + 1) + 1]) + name
    struct.pack_into('<III', pdb, 3 * page + 40, 1, 1, 41)
    file.write_bytes(pdb)


legacy = root / 'PIONEER/rekordbox/export.pdb'
write_legacy_export(legacy)
legacy_catalogue = catalogue(root, 'both-exports')
assert legacy_catalogue['sourceKind'] == 'legacy-usb'
[legacy_track] = legacy_catalogue['tracks']
assert legacy_track['title'] == 'Legacy selection' and legacy_track['id'] == 1
[legacy_playlist] = legacy_catalogue['playlists']
assert legacy_playlist['contentId'] == 'legacy-usb:playlist:41:0:Legacy playlist'
assert legacy_catalogue['entries'] == [dict(playlistId=41, trackId=1, entryIndex=1)]
legacy_selector = legacy_track.get('contentId', str(legacy_track['id']))
both_before = stamp(root)
legacy_prepared = out / 'legacy-prepared.json'
run([*adapter, 'track', root, legacy_selector, legacy_prepared])
assert read(legacy_prepared.name)['prepared'] and read(legacy_prepared.name)['title'] == 'Legacy selection'
run([*adapter, 'track', root, 'legacy-usb:1', out / 'short-legacy-selector.json'])
assert read('short-legacy-selector.json')['audio'] == read(legacy_prepared.name)['audio']
checks['native-legacy-drag-render'] = native_render(root, legacy_track['id'], 1, 'legacy', expected_tracks=1)
assert stamp(root) == both_before

# Re-exporting the same USB format can recycle a row ID for a different file.
# A load carrying the original browser selector must never open that file.
original_pdb = legacy.read_bytes()
replacement = root / 'Contents/replacement.wav'
shutil.copyfile(root / 'Contents/tone.wav', replacement)
write_legacy_export(legacy, '/Contents/replacement.wav', 'Replacement selection')
reused_before = stamp(root)
run([*adapter, 'track', root, legacy_selector, out / 'reused-legacy-row.json'],
    'USB export track changed. Refresh the library and choose the track again')
assert not (out / 'reused-legacy-row.json').exists() and stamp(root) == reused_before
[replacement_track] = catalogue(root, 'after-legacy-row-reuse')['tracks']
assert replacement_track['id'] == legacy_track['id'] and replacement_track['contentId'] != legacy_selector
run([*adapter, 'track', root, replacement_track['contentId'], out / 'fresh-legacy-selection.json'])
assert read('fresh-legacy-selection.json')['title'] == 'Replacement selection'
assert Path(read('fresh-legacy-selection.json')['audio']).resolve() == replacement.resolve()
assert stamp(root) == reused_before
legacy.write_bytes(original_pdb)
replacement.unlink()
both_before = stamp(root)
checks['legacy-selector-rejects-reused-row'] = True

legacy.rename(legacy.with_suffix('.disabled'))
switched_catalogue = catalogue(root, 'after-legacy-removal')
assert switched_catalogue['sourceKind'] == 'onelibrary'
assert any(row['id'] == legacy_track['id'] and row['title'] != legacy_track['title']
           for row in switched_catalogue['tracks'])
switched_before = stamp(root)
run([*adapter, 'track', root, legacy_selector, out / 'stale-legacy-load.json'],
    'USB export changed. Refresh the library and choose the track again')
assert not (out / 'stale-legacy-load.json').exists() and stamp(root) == switched_before
checks['legacy-selector-does-not-fall-through'] = True

legacy.with_suffix('.disabled').rename(legacy)
explicit_modern = out / 'one-with-legacy-present.json'
run([*adapter, 'track', root, track['contentId'], explicit_modern])
assert read(explicit_modern.name)['title'] == 'Prepared USB Track'
assert stamp(root) == both_before
checks['explicit-onelibrary-selection-uses-original-format'] = True

modern_db = root / 'PIONEER/rekordbox/exportLibrary.db'
modern_db.rename(modern_db.with_suffix('.disabled'))
legacy_only = stamp(root)
run([*adapter, 'track', root, track['contentId'], out / 'stale-onelibrary-load.json'],
    'USB export changed. Refresh the library and choose the track again')
assert not (out / 'stale-onelibrary-load.json').exists() and stamp(root) == legacy_only
modern_db.with_suffix('.disabled').rename(modern_db)
assert stamp(root) == both_before
checks['onelibrary-selector-does-not-fall-through'] = True


def refresh_selection():
    """Drive the normal refresh callback with generated, device-free discovery."""
    import importlib

    probe = importlib.import_module('mixed-analysis-playback-acceptance')
    directory = out / 'usb-refresh'
    directory.mkdir()
    export = directory / 'export'
    shutil.copytree(out / 'plain-wal', export)
    legacy_copy = export / 'PIONEER/rekordbox/export.pdb'
    if legacy_copy.exists():
        legacy_copy.unlink()  # Only the isolated copy should present OneLibrary.
    database = export / 'PIONEER/rekordbox/exportLibrary.db'
    booth = probe.Booth('a', directory, exe, 'http://127.0.0.1:1', None, False, False, offline_solo=True)
    try:
        def command(**values):
            booth.command(**values)
            probe.wait_for(lambda: booth.report()['commandId'] == len(booth.commands), 'command applied')

        def library():
            return booth.report()['libraryState']

        tone = export / 'Contents/tone.wav'
        command(t='load', deck=0, source=str(tone))
        probe.wait_for(lambda: booth.report()['decks'][0]['ready'], 'on-air fixture ready')
        command(t='ui-control', path='ch0.fader', value=.8)
        command(t='play', deck=0)
        probe.wait_for(lambda: booth.report()['decks'][0]['nativePlaying'], 'deck playing')
        native_id = booth.report()['decks'][0]['nativeTrackId']
        command(t='library-ui', action='source', root=str(export))
        probe.wait_for(lambda: len(library()['rows']) == 2 and not library()['reading'], 'initial USB catalogue')
        command(t='library-ui', action='playlist', id=3)  # Ordered tracks under Folder.
        probe.wait_for(lambda: library()['rows'][0]['contentId'] == 'onelibrary:22', 'playlist selected')
        command(t='library-ui', action='select', row=1)
        selected = library()['drag']['contentId']
        assert selected == 'onelibrary:' + str(track_id)
        generation = library()['generation']

        with closing(sqlite3.connect(database)) as connection, connection:
            # Insert ahead of the selected playlist so its display ID changes.
            connection.execute("INSERT INTO playlist VALUES(20,0,'Earlier playlist',0,0)")
            connection.execute("INSERT INTO content VALUES(33,'Outside playlist',12000,"
                               "'/Contents/wal.wav','',7,4)")
            connection.execute("UPDATE content SET title='Refreshed selection' WHERE content_id=?", (track_id,))
        before = stamp(export)
        start = booth.report()['recordingReport']['acceptedFrames']
        command(t='library-ui', action='refresh-sources', roots=[str(export)])
        probe.wait_for(lambda: library()['generation'] > generation and not library()['reading'],
                       'USB refresh settled')
        refreshed = library()
        assert [row['title'] for row in refreshed['rows']] == ['WAL track', 'Refreshed selection'], refreshed
        assert refreshed['drag']['contentId'] == selected, refreshed

        # Missing USB sources still clear the table and cannot start a fresh drag.
        command(t='library-ui', action='refresh-sources', roots=[])
        assert not library()['rows'] and library()['drag'] is None, library()
        assert booth.report()['decks'][0]['nativeTrackId'] == native_id
        assert booth.report()['decks'][0]['nativePlaying']
        end = probe.wait_for(lambda: booth.report()['recordingReport']['acceptedFrames']
                             if booth.report()['recordingReport']['acceptedFrames'] >= start + 48000 else None,
                             'programme continued through refresh')
        booth.command(t='finish-probe')
        assert booth.process.wait(timeout=15) == 0
        final = booth.report()
        assert final['status'] == 'CAPTURED' and final['sourceSoftware'] and not final['audioDeviceOpened']
        assert stamp(export) == before
        evidence = probe.programme_evidence(booth, start, end)
        assert evidence['recordingReport']['rejectedFrames'] == 0
        return dict(selectedTrack=selected, rows=[row['title'] for row in refreshed['rows']],
                    generation=refreshed['generation'], removedUsbCleared=True,
                    recordedFrames=evidence['recordedFrames'], programmeBlocks=evidence['inspectedBlocks'])
    finally:
        if booth.process.poll() is None:
            booth.process.terminate()
            booth.process.wait(timeout=5)


if windows:
    checks['native-usb-refresh-selection'] = refresh_selection()

result = dict(status='PASS', platform=sys.platform, exportFixture='plain' if args.plain_only else 'plain and encrypted',
              checks=checks, scope='Generated databases, actual desktop drag/load and native offline render. No physical device opened.')
(out / 'result.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
print(json.dumps(result, indent=2))
