"""Check Offline Solo replacement with the packaged source engine and no physical devices."""
import argparse
import array
import base64
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import time
import wave

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--exe', type=Path, required=True)
parser.add_argument('--out', type=Path, required=True)
parser.add_argument('--aggregate-memory', action='store_true',
                    help='Exercise real engine admission with 128 and 400 MiB decoded tracks')
args = parser.parse_args()
exe = args.exe.resolve(strict=True)
out = args.out.resolve()
out.mkdir(parents=True, exist_ok=False)

def tone(name, frequency):
    file = out / (name + '.wav')
    pcm = array.array('h')
    for i in range(24000 * 12):
        pcm.extend((round(12000 * math.sin(2 * math.pi * i * frequency / 24000)),
                    round(9000 * math.sin(2 * math.pi * i * frequency * 1.5 / 24000))))
    with wave.open(str(file), 'wb') as wav:
        wav.setparams((2, 2, 24000, 0, 'NONE', 'not compressed'))
        wav.writeframes(pcm.tobytes())
    return file, hashlib.sha256(file.read_bytes()).hexdigest()

def preparation(name, bpm, cue):
    return dict(title=name, prepared=True, bpm=bpm, firstBeatSec=0, key='6A',
                variable=False, beats=[], hotCues=[dict(hotCue=1, timeSec=cue)],
                threeBand=base64.b64encode(bytes((25,50,75))*1800).decode())

def sized_audio(name, decoded_mib):
    file = out / (name + '.wav')
    # PCM16 on disk, Float32 in the source engine. Generate in bounded chunks.
    block = struct.pack('<hh', 2000, -2000) * (1024 * 128)
    with wave.open(str(file), 'wb') as wav:
        wav.setparams((2, 2, 192000, 0, 'NONE', 'not compressed'))
        for _ in range(decoded_mib):
            wav.writeframesraw(block)
    with file.open('rb') as stream:
        return file, hashlib.file_digest(stream, 'sha256').hexdigest()

original, original_id = tone('original', 220)
replacement, replacement_id = tone('replacement', 330)
if args.aggregate_memory:
    other, other_id = sized_audio('other-deck', 128)
    large, large_id = sized_audio('large-replacement', 400)
missing = out / 'missing.wav'
corrupt = out / 'corrupt.wav'
corrupt.write_bytes(b'truncated audio file')
unsupported_rate = out / 'unsupported-rate.wav'
with wave.open(str(unsupported_rate), 'wb') as wav:
    wav.setparams((2, 2, 4000, 0, 'NONE', 'not compressed'))
    wav.writeframes(struct.pack('<hh', 1000, -1000) * 4000)
too_short = out / 'three-samples.wav'
with wave.open(str(too_short), 'wb') as wav:
    wav.setparams((2, 2, 48000, 0, 'NONE', 'not compressed'))
    wav.writeframes(struct.pack('<hhhhhh', 1000, -1000, 500, -500, 300, -300))
state = out / 'probe.json'
config = out / 'probe-config.json'
duration = 38000 if args.aggregate_memory else 18000
config.write_text(json.dumps(dict(service='http://127.0.0.1:1', offlineSolo=True,
                                  sharedTracks=True, sourceSoftware=True, durationMs=duration)))
proc = subprocess.Popen([str(exe), '--shared-mixer-probe', str(config), str(state)],
                        env={**os.environ, 'SYZYGY_NATIVE_PREVIEW_HOME':str(out / 'profile')},
                        creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
commands = []
checks = {}

def wait(label, predicate, seconds=9):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        try:
            report = json.loads(state.read_text(encoding='utf-8'))
            if predicate(report):
                return report
        except (OSError, ValueError, KeyError):
            pass
        if proc.poll() is not None:
            break
        time.sleep(.035)
    raise RuntimeError(label)

def issue(*actions):
    for command in actions:
        commands.append(dict(id=len(commands)+1, command={'deck':0, **command}))
    channel = out / 'probe.commands.json'
    staged = channel.with_suffix('.tmp')
    staged.write_text(json.dumps(commands), encoding='utf-8')
    deadline = time.monotonic() + 2
    while True:
        try:
            staged.replace(channel)
            break
        except PermissionError:
            if time.monotonic() >= deadline:
                raise
            time.sleep(.02)
    return wait('Command acknowledgement', lambda r:r['commandId']==len(commands))

def deck(report):
    return report['decks'][0]

def load(file, prepared=None):
    return dict(t='load', source=str(file), preparation=prepared)

def result(status, **data):
    (out / 'result.json').write_text(json.dumps(dict(status=status, checks=checks, **data), indent=2))

try:
    wait('Software audio ready', lambda r:r['audioReady'] and r['recording']
         and r['sourceSoftware'] and not r['audioDeviceOpened'])
    issue(load(original, preparation('Original', 120., 1.5)))
    wait('Original loaded', lambda r:deck(r)['ready'] and deck(r)['identity']==original_id)
    issue(dict(t='seek', position=4), dict(t='auto-loop'))
    before = deck(wait('Original loop active', lambda r:deck(r)['loop']['active']))
    fields = ('identity','nativeTrackId','gridBpm','cueBank','waveBytes','loop','uiPosition')
    saved = {field:before[field] for field in fields}
    checks['originalPrepared'] = saved

    for file in (missing, corrupt):
        issue(load(file))
        failed = wait('Load error reported', lambda r:'Cannot load track' in r['message'])
        after = deck(failed)
        assert after['ready'] and all(after[field]==saved[field] for field in fields), {
            'failure':file.name,'identity':after['identity'],'ready':after['ready'],
            'nativeTrackId':after['nativeTrackId'],'expectedIdentity':original_id,
            'expectedNativeTrackId':saved['nativeTrackId']}
        checks[file.stem + 'RetainsDeck'] = True

    for file, problem in ((unsupported_rate, 'sample rate'), (too_short, 'four audio frames')):
        issue(load(file, preparation(file.stem, 125., 0.)))
        rejected = wait('The deck either rejects the format or reaches upload',
                        lambda r: 'Cannot load track' in r['message'] or 'Deck buffering stopped' in r['message'])
        after = deck(rejected)
        checks[file.stem] = dict(error=rejected['message'], identity=after['identity'],
                                ready=after['ready'], nativeTrackId=after['nativeTrackId'])
        assert problem in rejected['message'] and after['ready'] and all(
            after[field] == saved[field] for field in fields), checks[file.stem]

    issue(dict(t='play'))
    wait('Retained track still plays', lambda r:deck(r)['nativePlaying'] and deck(r)['identity']==original_id)
    time.sleep(.35)
    issue(dict(t='play'))
    wait('Retained track paused', lambda r:not deck(r)['nativePlaying'])
    checks['retainedTrackPlays'] = True

    issue(load(replacement, preparation('Replacement', 126., 2.25)), dict(t='play'))
    playing = deck(wait('Play cancels a preparing replacement', lambda r:
                        'Replacement cancelled because the deck is in use' in r['message'] and deck(r)['nativePlaying']))
    assert playing['identity']==original_id and playing['nativeTrackId']==saved['nativeTrackId']
    issue(dict(t='play'))
    wait('Original paused after cancelling replacement', lambda r:not deck(r)['nativePlaying'])
    checks['playingDeckNotReplaced'] = True

    issue(load(corrupt), load(replacement, preparation('Replacement', 126., 2.25)))
    recovered = deck(wait('New replacement ready after superseding failed request', lambda r:
                          deck(r)['ready'] and deck(r)['identity']==replacement_id))
    assert recovered['gridBpm']==126 and recovered['cueBank'][0]['timeSec']==2.25
    assert recovered['nativeTrackId']!=saved['nativeTrackId']
    checks['newestValidReplacementWins'] = True
    if args.aggregate_memory:
        issue(dict(load(other, preparation('Other deck', 125., 1.5)), deck=1))
        wait('128 MiB deck ready', lambda r:r['decks'][1]['ready'] and r['decks'][1]['identity']==other_id, 15)
        issue(dict(t='play', deck=1))
        playing = wait('Other deck playing', lambda r:r['decks'][1]['nativePlaying'])
        other_native_id = playing['decks'][1]['nativeTrackId']
        retained = {field:deck(playing)[field] for field in fields}
        issue(load(large, preparation('Large replacement', 131., 2.)))
        rejected = wait('Aggregate admission decision',
                        lambda r:'Cannot load track' in r['message'] or 'Deck buffering stopped' in r['message'], 15)
        checks['aggregateDecision'] = dict(message=rejected['message'], identity=deck(rejected)['identity'],
                                           nativeTrackId=deck(rejected)['nativeTrackId'])
        assert 'deck audio memory' in rejected['message'], checks['aggregateDecision']
        assert deck(rejected)['ready'] and all(deck(rejected)[field]==retained[field] for field in fields), rejected
        assert rejected['decks'][1]['nativePlaying'] and rejected['decks'][1]['nativeTrackId']==other_native_id
        issue(dict(t='unload', deck=1))
        wait('Other deck ejected', lambda r:not r['decks'][1]['identity'])
        issue(load(large, preparation('Large replacement', 131., 2.)))
        retried = deck(wait('400 MiB track ready after eject', lambda r:deck(r)['ready'] and deck(r)['identity']==large_id, 15))
        assert retried['gridBpm']==131 and retried['cueBank'][0]['timeSec']==2.
        checks['aggregateRetryAfterEject'] = True
    final = wait('Take finalized', lambda r:r['status']=='CAPTURED', duration/1000+4)
    assert proc.wait(timeout=5)==0 and not final['audioDeviceOpened']
    assert final['recordingReport']['status']=='PASS' and final['recordingReport']['droppedFrames']==0
    wav = (out / 'probe.wav').read_bytes()
    offset = 12
    while offset + 8 <= len(wav):
        chunk, size = struct.unpack_from('<4sI', wav, offset)
        if chunk == b'data':
            samples = array.array('f', wav[offset+8:offset+8+size])
            assert len(samples) == 2 * final['recordingReport']['writtenFrames']
            assert max(abs(value) for value in samples) > .01
            break
        offset += 8 + size + (size & 1)
    else:
        raise AssertionError('Programme WAV has no audio data')
    checks['recordingCompleted'] = True
    result('PASS')
except BaseException as error:
    result('FAIL', error=str(error))
    raise
finally:
    if proc.poll() is None:
        proc.kill()
        proc.wait(timeout=5)
