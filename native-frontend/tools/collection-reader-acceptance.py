"""Read-only collection, prepared analysis, stable IDs and committed-WAL tests."""
import argparse
import base64
import hashlib
import json
import os
from pathlib import Path
import shutil
import sqlite3
import struct
import subprocess
import wave
from collection_fixture import image, write_fixture

p = argparse.ArgumentParser()
p.add_argument('--node', required=True, type=Path)
p.add_argument('--out', required=True, type=Path)
a = p.parse_args()
out = a.out.resolve()
out.mkdir(parents=True, exist_ok=False)
native = Path(__file__).resolve().parents[1]
runtime = out / 'runtime'
runtime.mkdir()
for source in (native / 'Library').glob('*.mjs'):
    shutil.copy2(source, runtime / source.name)
shutil.copy2(native / 'tools/collection-library.mjs', runtime)
audio = out / 'tone.wav'
with wave.open(str(audio), 'wb') as f:
    f.setnchannels(2)
    f.setsampwidth(2)
    f.setframerate(24000)
    f.writeframes(struct.pack('<hh', 1000, -1000) * (40 * 24000))
db = write_fixture(out / 'collection', audio)
env = {**os.environ, 'APPDATA': str(out / 'roaming'), 'LOCALAPPDATA': str(out / 'local')}
rows = []


def run(label, operation, source=db, identity=None, fail=None):
    output = out / (label + '.json')
    files = [source, Path(str(source) + '-wal'), db.parent / 'share/ANLZ/track.DAT', audio]
    digest = lambda: {str(f): hashlib.sha256(f.read_bytes()).hexdigest() for f in files if f.exists()}
    before = digest()
    command = [str(a.node), str(runtime / 'collection-library.mjs'), operation, str(source)]
    if identity is not None:
        command.append(identity)
    command.append(str(output))
    result = subprocess.run(command, capture_output=True, text=True, timeout=30, env=env)
    assert digest() == before, 'Reader changed a source file'
    if fail:
        assert result.returncode != 0 and fail in result.stderr, (label, result.stderr)
        assert not output.exists()
        data = None
    else:
        assert result.returncode == 0, (label, result.stderr)
        data = json.loads(output.read_text(encoding='utf-8'))
    rows.append({'case': label, 'status': 'PASS', 'sourcesUnchanged': True})
    return data


try:
    # Validate the independently generated file with SQLite's own reader first.
    with sqlite3.connect(db.as_uri() + '?mode=ro', uri=True) as check:
        assert check.execute('select count(*) from djmdContent').fetchone()[0] == 2
    catalog = run('catalog', 'catalog')
    assert len(catalog['tracks']) == 2 and len(catalog['playlists']) == 2 and len(catalog['entries']) == 2
    assert catalog['cueTablePresent'] and catalog['tracks'][0]['contentId'] == 'alpha'
    track = run('prepared', 'track', identity='alpha')
    assert track['prepared'] and track['bpm'] == 120 and len(track['beats']) == 80
    assert len(base64.b64decode(track['threeBand'])) == 18000
    assert track['hotCues'][0]['comment'] == 'DB cue' and track['hotCues'][0]['color'] == {'r': 48, 'g': 90, 'b': 255}
    assert track['hotCues'][1]['loopTimeSec'] == 4
    unprepared = run('unprepared', 'track', identity='beta')
    assert not unprepared['prepared'] and not unprepared['hotCues']
    db.write_bytes(image(audio, title='Reordered alpha', reverse=True))
    changed = run('stable-content-id', 'track', identity='alpha')
    assert changed['id'] == 2 and changed['title'] == 'Reordered alpha'
    run('obsolete-numeric-row', 'track', identity='1', fail='no longer in this collection')
    db.write_bytes(image(audio, cue=False))
    assert run('deleted-cues', 'track', identity='alpha')['hotCues'] == []
    db.write_bytes(image(audio))
    header = struct.pack('>8I', 0x377f0682, 3007000, 4096, 0, 1, 2, 0, 0)
    frame = lambda data, commit: struct.pack('>6I', 6, commit, 1, 2, 0, 0) + data[5 * 4096:6 * 4096]
    wal = Path(str(db) + '-wal')
    wal.write_bytes(header + frame(image(audio, title='Committed alpha'), 9) + frame(image(audio, title='UNCOMMITTED alpha'), 0))
    assert run('plain-committed-prefix', 'catalog')['tracks'][0]['title'] == 'Committed alpha'
    encrypted = db.parent / 'encrypted.db'
    encrypted_wal = Path(str(encrypted) + '-wal')
    subprocess.run([str(a.node), str(native / 'tools/collection-encrypt-fixture.mjs'), str(db), str(encrypted), str(wal), str(encrypted_wal)], check=True, timeout=30)
    assert run('encrypted-committed-prefix', 'catalog', source=encrypted)['tracks'][0]['title'] == 'Committed alpha'
    assert run('encrypted-preparation', 'track', source=encrypted, identity='alpha')['prepared']
    wal.unlink()
    db.write_bytes(image(audio, analysis='/../outside.DAT'))
    invalid = run('analysis-traversal', 'track', identity='alpha')
    assert not invalid['prepared'] and 'Invalid collection analysis path' in invalid['analysisError']
    db.write_bytes(image(audio))
    options = Path(env['APPDATA']) / 'Pioneer/rekordboxAgent/storage/options.json'
    options.parent.mkdir(parents=True)
    custom = out / 'custom-analysis'
    (custom / 'ANLZ').mkdir(parents=True)
    shutil.copy2(db.parent / 'share/ANLZ/track.DAT', custom / 'ANLZ/track.DAT')
    (db.parent / 'share/ANLZ/track.DAT').unlink()
    options.write_text(json.dumps({'options': [['db-path', str(db)], ['analysis-data-root-path', str(custom)]]}))
    assert str(db) in run('configured-discovery', 'sources')['sources']
    assert run('configured-analysis-root', 'track', identity='alpha')['prepared']
    run('missing-content', 'track', identity='deleted', fail='no longer in this collection')
    result = {'status': 'PASS', 'rows': rows, 'scope': 'Independent populated SQLite fixtures, synthetic encrypted pages/WAL and read-only helper. Includes committed page followed by uncommitted rewrite. No claim of an independently validated SQLCipher writer or populated personal collection.'}
    (out / 'result.json').write_text(json.dumps(result, indent=2))
    print(json.dumps(result, indent=2))
except Exception as error:
    (out / 'result.json').write_text(json.dumps({'status': 'FAIL', 'error': str(error), 'rows': rows}, indent=2))
    raise
