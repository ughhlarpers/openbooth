"""Actual Solo decode/analysis staging, gated owned worker and device-free IPC."""
import argparse
import base64
import ctypes
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import struct
import subprocess
import time
import wave

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--exe', type=Path, required=True)
p.add_argument('--out', type=Path, required=True)
a = p.parse_args()
exe = a.exe.resolve(strict=True)
out = a.out.resolve()
out.mkdir(parents=True, exist_ok=False)
sha = lambda f: hashlib.sha256(f.read_bytes()).hexdigest()
runtime = {f.relative_to(exe.parent).as_posix(): sha(f) for f in exe.parent.rglob('*') if f.is_file()}
copied = out / 'runtime'
shutil.copytree(exe.parent, copied)
gates = out / 'gates'
gates.mkdir()
(copied / 'analyze-original.cjs').write_bytes((copied / 'analyze.cjs').read_bytes())
(copied / 'analyze.cjs').write_text(
    "const fs=require('node:fs'),path=require('node:path');const root=" + json.dumps(str(gates)) + ";"
    "const stem=path.join(root,process.argv[6]);fs.writeFileSync(stem+'.pid',String(process.pid));fs.appendFileSync(stem+'.entered','x');"
    "while(!fs.existsSync(stem+'.release'))Atomics.wait(new Int32Array(new SharedArrayBuffer(4)),0,0,25);"
    "require('./analyze-original.cjs');\n", encoding='utf-8')
kernel = ctypes.WinDLL('kernel32', use_last_error=True)
kernel.OpenProcess.argtypes = [ctypes.c_uint, ctypes.c_bool, ctypes.c_uint]
kernel.OpenProcess.restype = ctypes.c_void_p
kernel.WaitForSingleObject.argtypes = [ctypes.c_void_p, ctypes.c_uint]
kernel.TerminateProcess.argtypes = [ctypes.c_void_p, ctypes.c_uint]
kernel.CloseHandle.argtypes = [ctypes.c_void_p]
helpers = {}


def held(identity):
    if not (gates / (identity + '.entered')).exists():
        return False
    if identity not in helpers:
        pid = int((gates / (identity + '.pid')).read_text())
        handle = kernel.OpenProcess(0x100001, False, pid)
        if not handle:
            raise RuntimeError('Cannot retain exact owned analyzer process')
        helpers[identity] = handle
    return True


commands, checks = [], []
child = None
result = {'status': 'FAIL', 'scope': 'Actual native Solo UI/decoder/analysis worker; simulated audio IPC; no devices or WAN',
          'runtimeFiles': runtime, 'checks': checks}


def report():
    # The native acceptance writer briefly owns the file exclusively. A
    # required observation retries publication, never substitutes empty data.
    deadline = time.monotonic() + 1
    while True:
        try:
            data = json.loads((out / 'app.json').read_text(encoding='utf-8'))
            if not isinstance(data, dict) or not isinstance(data.get('decks'), list):
                raise ValueError('Incomplete native report')
            return data
        except (OSError, ValueError):
            if time.monotonic() >= deadline:
                raise OSError('Native report remained unavailable')
            time.sleep(.005)


def deck(i=0):
    return report()['decks'][i]


def wait(test, label, seconds=12):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if child and child.poll() is not None:
            raise RuntimeError('Native app exited: ' + str(child.returncode))
        try:
            if test():
                return
        except (KeyError, IndexError, TypeError, OSError, ValueError):
            pass
        time.sleep(.025)
    raise RuntimeError('Timed out: ' + label)


def command(value):
    commands.append({'id': len(commands) + 1, 'command': value})
    temp = out / 'app.commands.tmp'
    temp.write_text(json.dumps(commands), encoding='utf-8')
    os.replace(temp, out / 'app.commands.json')


def mark(name):
    checks.append(name)
    (out / (name + '.json')).write_text(json.dumps(report(), indent=2), encoding='utf-8')
    print('PASS', name, flush=True)


def fixture(name, frequency):
    file = out / name
    with wave.open(str(file), 'wb') as output:
        output.setparams((2, 2, 8000, 160000, 'NONE', 'not compressed'))
        for second in range(20):
            pcm = bytearray()
            for n in range(8000):
                t = second + n / 8000
                amplitude = .6 * math.exp(-((t - .125) % .5) * 50)
                sample = int(32767 * amplitude * math.sin(2 * math.pi * frequency * t))
                pcm.extend(struct.pack('<hh', sample, sample))
            output.writeframes(pcm)
    return file, sha(file)


try:
    first, first_id = fixture('native-a.wav', 440)
    other, other_id = fixture('native-c.wav', 330)
    cancelled_source, cancelled_id = fixture('native-d.wav', 220)
    preparation = dict(prepared=True, bpm=125., firstBeatSec=.25, key='6A',
        title='Prepared replacement', variable=False, beats=[], hotCues=[],
        threeBand=base64.b64encode(bytes([30, 60, 90]) * 100).decode(), rgb='')
    config = out / 'config.json'
    config.write_text(json.dumps(dict(offlineSolo=True, sharedTracks=True,
        deviceFreeIpc=True, durationMs=90000)), encoding='utf-8')
    child = subprocess.Popen([str(copied / exe.name), '--shared-mixer-probe', str(config), str(out / 'app.json')],
        env={**os.environ, 'SYZYGY_NATIVE_PREVIEW_HOME': str(out / 'profile')},
        creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
    wait(lambda: report().get('audioReady'), 'device-free app ready')
    command(dict(t='load', deck=0, source=str(first)))
    command(dict(t='enter-room', config={'service':'http://127.0.0.1:1','mode':'host'}, expectRejected=True))
    wait(lambda: 'Wait for analysis' in report()['message'], 'room entry waits for queued decode')
    mark('room-admission-blocked-from-load-intent')
    wait(lambda: held(first_id), 'actual analysis worker held')
    wait(lambda: deck()['ready'] and deck()['identity'] == first_id,
         'decoded audio ready BEFORE analysis releases', 4)
    assert deck()['gridBpm'] == 0 and not deck()['syncEnabled']
    mark('decoded-audio-ready-before-analysis')
    command(dict(t='enter-room', config={'service':'http://127.0.0.1:1','mode':'host'}, expectRejected=True))
    wait(lambda: 'Wait for analysis' in report()['message'], 'incomplete analysis blocks room admission')
    mark('room-admission-waits-for-authoritative-analysis')
    command(dict(t='load', deck=1, source=str(other), preparation=preparation))
    wait(lambda: deck(1)['ready'], 'prepared second deck bypasses held analysis', 4)
    assert deck(1)['gridBpm'] == 125
    mark('prepared-load-not-blocked-by-analysis')
    command(dict(t='seek', deck=0, position=1.25))
    wait(lambda: abs(deck()['uiPosition'] - 1.25) < .03, 'resolved seek')
    command(dict(t='hot', deck=0, slot=2, replace=True))
    wait(lambda: deck()['cueBank'][2] is not None, 'local cue edit before analysis')
    saved_cue = deck()['cueBank'][2]
    native_id = deck()['nativeTrackId']
    command(dict(t='load', deck=0, source=str(out / 'missing-replacement.wav')))
    wait(lambda: 'Cannot load track' in report()['message'], 'invalid replacement while analysis is held')
    assert deck()['identity']==first_id and deck()['ready'] and deck()['analysisInFlight']
    assert deck()['nativeTrackId']==native_id and deck()['cueBank'][2]==saved_cue
    assert kernel.WaitForSingleObject(helpers[first_id], 0)==0x102, 'Original analyzer stopped'
    mark('failed-replacement-retains-current-audio-and-analysis')

    command(dict(t='load', deck=3, source=str(first)))
    wait(lambda: deck(3)['ready'], 'concurrent uncached load ready')
    command(dict(t='play', deck=0))
    wait(lambda: deck()['nativePlaying'], 'decoded programme starts')
    (gates / (first_id + '.release')).touch()
    wait(lambda: deck().get('analysisReadyPending') and deck()['waveBytes'] > 0,
         'analysis finishes while programme plays')
    assert deck()['nativePlaying'] and deck()['gridBpm'] == 0
    assert deck()['cueBank'][2] == saved_cue
    mark('late-grid-deferred-during-playback')
    command(dict(t='play', deck=0))
    wait(lambda: not deck()['nativePlaying'] and abs(deck()['gridBpm'] - 120) < .01,
         'pause installs completed grid')
    assert not deck()['analysisReadyPending'] and deck()['cueBank'][2] == saved_cue
    assert deck()['position'] >= 1.25
    assert deck()['nativeTrackId'] == native_id, 'Analysis completion reuploaded/reset native PCM'
    wait(lambda: not deck(3)['analysisInFlight'], 'concurrent same-file analysis reused')
    assert not deck(3)['analysisWorker'] and deck(3)['gridBpm'] == 120
    assert (gates / (first_id + '.entered')).read_text() == 'x'
    mark('concurrent-load-reuses-completed-analysis')
    mark('pause-applies-analysis-without-reupload-or-cue-loss')
    saved_grid = out / 'profile/SyzygyNativePreview/grids-v1' / (other_id + '.json')
    saved_grid.parent.mkdir(parents=True, exist_ok=True)
    saved_grid.write_text(json.dumps(dict(bpm=128., origin=.25, variable=False, beats=[])), encoding='utf-8')
    command(dict(t='load', deck=2, source=str(other)))
    wait(lambda: held(other_id) and deck(2)['ready'], 'second analysis held')
    command(dict(t='load', deck=3, source=str(first)))
    wait(lambda: deck(3)['ready'] and deck(3)['gridBpm'] > 0, 'cached deck bypasses held analysis', 4)
    assert deck(3)['analysisWorker'] is False
    mark('valid-cache-bypasses-busy-analysis-worker')
    command(dict(t='grid-input', deck=2, action='bpm', text='132'))
    wait(lambda: deck(2)['gridBpm'] == 132, 'manual grid during analysis')
    (gates / (other_id + '.release')).touch()
    wait(lambda: not deck(2)['analysisInFlight'] and not deck(2)['analysisReadyPending'], 'manual grid analysis applied')
    assert deck(2)['gridBpm'] == 132 and abs(deck(2)['baseGridBpm'] - 120) < .01
    mark('manual-grid-preserved-over-automatic-analysis')
    command(dict(t='load', deck=2, source=str(cancelled_source)))
    wait(lambda: held(cancelled_id) and deck(2)['ready'], 'cancelled generation analysis held')
    command(dict(t='unload', deck=2))
    command(dict(t='load', deck=2, source=str(first), preparation=preparation))
    wait(lambda: deck(2)['ready'] and deck(2)['gridBpm'] == 125, 'replacement ready after cancellation')
    (gates / (cancelled_id + '.release')).touch()
    time.sleep(.3)
    assert deck(2)['identity'] == first_id and deck(2)['gridBpm'] == 125
    mark('cancelled-analysis-cannot-overwrite-new-load')
    closing_track, closing_id = fixture('native-closing.wav', 550)
    command(dict(t='load', deck=1, source=str(closing_track)))
    wait(lambda: held(closing_id) and deck(1)['ready'] and deck(1)['identity']==closing_id,
         'closing fixture analysis held')
    command(dict(t='load', deck=1, source=str(out / 'missing-before-close.wav')))
    wait(lambda: 'Cannot load track' in report()['message'] and deck(1)['analysisInFlight'],
         'failed proposal retains held analysis before close')
    command(dict(t='close-app'))
    assert child.wait(timeout=8)==0, 'Native app failed to close cleanly'
    assert kernel.WaitForSingleObject(helpers[closing_id], 1000)==0, 'Owned analyzer remained after close'
    mark('close-cancels-retained-analysis')
    assert report()['engineSimulation'] and not report()['audioDeviceOpened']
    assert sha(first) == first_id and sha(other) == other_id and sha(cancelled_source) == cancelled_id
    assert {f.relative_to(exe.parent).as_posix(): sha(f) for f in exe.parent.rglob('*') if f.is_file()} == runtime
    result['status'] = 'PASS'
except Exception as error:
    result['error'] = repr(error)
    raise
finally:
    if child and child.poll() is None:
        command(dict(t='close-app'))
        try:
            child.wait(timeout=15)
        except subprocess.TimeoutExpired:
            child.terminate()
            child.wait(timeout=5)
            result['status'] = 'FAIL'
            result['cleanupError'] = 'Owned native app required forced termination'
    result['analyzerProcessesExited'] = True
    for handle in helpers.values():
        if kernel.WaitForSingleObject(handle,3000) != 0:
            kernel.TerminateProcess(handle,1)
            kernel.WaitForSingleObject(handle,3000)
            result['status'] = 'FAIL'
            result['analyzerProcessesExited'] = False
        kernel.CloseHandle(handle)
    result['nativeExitCode'] = child.returncode if child else None
    if result['nativeExitCode'] != 0:
        result['status'] = 'FAIL'
        result['cleanupError'] = 'Native process did not exit cleanly'
    (out / 'result.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')

if result['status'] != 'PASS':
    raise SystemExit('Staged readiness or cleanup failed; inspect result.json')
