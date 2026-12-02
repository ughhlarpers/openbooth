"""Real GUI normal-close under owned preparation and recorder worker pressure.

Only explicit device-free IPC and an owned loopback room service are used.
Inspect WAV bytes AFTER process exit; a pre-close PASS marker is insufficient.
"""
import argparse
import array
import base64
import ctypes
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import time
import wave


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, required=True)
    parser.add_argument('--out', type=Path, required=True)
    args = parser.parse_args()
    exe = args.exe.resolve(strict=True)
    root = Path(__file__).resolve().parents[2]
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    flags = getattr(subprocess, 'CREATE_NO_WINDOW', 0)
    env = os.environ.copy()
    env.pop('SYZYGY_NATIVE_PREVIEW_HOME', None)
    children, commands, handles, reports = {}, {}, {}, {}
    service = None
    log = (out / 'service.log').open('w', encoding='utf-8')

    def fingerprint():
        return {p.relative_to(exe.parent).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
                for p in exe.parent.rglob('*') if p.is_file()}

    original_runtime = fingerprint()
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.OpenProcess.argtypes = [ctypes.c_uint32, ctypes.c_int, ctypes.c_uint32]
    kernel.OpenProcess.restype = ctypes.c_void_p
    kernel.WaitForSingleObject.argtypes = [ctypes.c_void_p, ctypes.c_uint32]
    kernel.WaitForSingleObject.restype = ctypes.c_uint32
    kernel.CloseHandle.argtypes = [ctypes.c_void_p]

    def report(name):
        deadline = time.monotonic() + 2
        while True:
            try:
                return json.loads((out / (name + '.json')).read_text(encoding='utf-8'))
            except (FileNotFoundError, PermissionError, json.JSONDecodeError):
                if time.monotonic() >= deadline:
                    raise
                time.sleep(.005)

    def wait(predicate, label, seconds=15):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            try:
                value = predicate()
                if value:
                    return value
            except (FileNotFoundError, PermissionError, json.JSONDecodeError):
                pass
            time.sleep(.025)
        raise RuntimeError('Timed out: ' + label)

    def command(name, value):
        commands[name].append(dict(id=len(commands[name]) + 1, command=value))
        path = out / (name + '.commands.json')
        temporary = path.with_suffix('.tmp')
        temporary.write_text(json.dumps(commands[name]), encoding='utf-8')
        wait(lambda: replace(temporary, path), 'publish command', 2)

    def replace(source, target):
        os.replace(source, target)
        return True

    def retained_children(name):
        # Read PID relationships only; never expose process command lines/secrets.
        result = subprocess.run(['powershell.exe', '-NoProfile', '-Command',
                                 'Get-CimInstance Win32_Process | Select-Object ProcessId,ParentProcessId,Name | ConvertTo-Json -Compress'],
                                capture_output=True, text=True, check=True, timeout=10,
                                creationflags=flags)
        rows = json.loads(result.stdout)
        parents = {children[name].pid}
        while True:
            found = {int(p['ProcessId']) for p in rows if int(p['ParentProcessId']) in parents}
            if found <= parents:
                break
            parents |= found
        captured = []
        for pid in parents - {children[name].pid}:
            handle = kernel.OpenProcess(0x00100000, 0, pid)  # SYNCHRONIZE, read-only lifetime wait
            if handle:
                captured.append((pid, handle))
        if not captured:
            raise RuntimeError('No owned helper process handles captured')
        handles[name] = captured

    def audio_after_exit(name):
        data = (out / (name + '.wav')).read_bytes()
        if data[:4] != b'RIFF' or data[8:12] != b'WAVE':
            raise RuntimeError('Recording has no finalized WAV header')
        if struct.unpack_from('<I', data, 4)[0] + 8 != len(data):
            raise RuntimeError('Unfinalized RIFF size after process exit')
        chunks, offset = {}, 12
        while offset + 8 <= len(data):
            tag, length = struct.unpack_from('<4sI', data, offset)
            chunks[tag] = data[offset + 8:offset + 8 + length]
            offset += 8 + length + (length & 1)
        expected = b''.join(struct.pack('<ff', .1 * i / 1000, -.2 * i / 1000) for i in range(1000))
        if chunks.get(b'data') != expected:
            raise RuntimeError('Close failed to preserve the exact 1000-frame stereo programme')
        return dict(frames=1000, exactStereoSamples=True, finalRiffLength=len(data),
                    sha256=hashlib.sha256(data).hexdigest())

    def close(name):
        retained_children(name)
        before = report(name)
        began = time.monotonic()
        command(name, dict(t='close-app'))
        children[name].wait(timeout=8)
        elapsed = (time.monotonic() - began) * 1000
        if children[name].returncode:
            raise RuntimeError('App failed during normal close: ' + name)
        last = report(name)
        if last['status'] != 'CLOSING' or not last['engineSimulation'] or last['audioDeviceOpened']:
            raise RuntimeError('Close did not use the live device-free GUI path')
        for pid, handle in handles[name]:
            if kernel.WaitForSingleObject(handle, 3000) != 0:
                raise RuntimeError('Owned helper remained alive after app exit: ' + str(pid))
        if Path(last['temporaryDirectory']).exists() or Path(last['acceptanceProfile']).exists():
            raise RuntimeError('Generated temporary/profile directory survived normal close')
        reports[name] = dict(closeMs=elapsed, ownedHelpersExited=len(handles[name]),
                             temporaryAndAutomaticProfileRemoved=True,
                             recordingBeforeClose=before['recording'],
                             finalizingBeforeClose=before['recordFinalizing'],
                             preparationHeldBeforeClose=before['preparationHeld'],
                             recorderWorkerHeldBeforeClose=before['recordingFinalizerHeld'],
                             recording=audio_after_exit(name))
        print('PASS normal close', name, round(elapsed, 2), 'ms', flush=True)

    try:
        service = subprocess.Popen([str(exe.parent / 'node.exe'),
                                    str(root / 'native-frontend/tools/room-test-service.mjs')],
                                   stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log,
                                   text=True, creationflags=flags)
        url = json.loads(service.stdout.readline())['url']
        if not url.startswith(('ws://127.0.0.1:', 'http://127.0.0.1:')):
            raise RuntimeError('Refusing non-loopback service')
        for name, mode in [('a', 'host'), ('b', 'join')]:
            config = dict(service=url, mode=mode, code=report('a')['session']['room'] if name == 'b' else None,
                          peer=name * 4, name=name, sharedTracks=True, deviceFreeIpc=True, durationMs=90000)
            path = out / (name + '.config.json')
            path.write_text(json.dumps(config), encoding='utf-8')
            commands[name] = []
            children[name] = subprocess.Popen([str(exe), '--shared-mixer-probe', str(path),
                                                str(out / (name + '.json'))], env=env, creationflags=flags)
            wait(lambda: report(name)['recording'] and report(name)['session']['phase'] == 'joined', 'recording/join ' + name)
        wait(lambda: report('a')['session']['compatiblePeers'] == 1
             and report('a')['session']['clockSynced'] and report('b')['session']['clockSynced'],
             'compatible peers and shared clock')
        source = out / 'source.wav'
        with wave.open(str(source), 'wb') as stream:
            stream.setnchannels(2)
            stream.setsampwidth(2)
            stream.setframerate(8000)
            stream.writeframes(array.array('h', [1000, -2000] * 8000).tobytes())
        source_hash = hashlib.sha256(source.read_bytes()).hexdigest()
        preparation = dict(prepared=True, bpm=120., firstBeatSec=.25, title='Shutdown fixture',
                           variable=False, beats=[], hotCues=[dict(hotCue=1, timeSec=.5, comment='Retained')],
                           threeBand=base64.b64encode(bytes([30, 60, 90]) * 100).decode(), rgb='')
        command('a', dict(t='hold-shared-preparation', deck=0))
        wait(lambda: report('a')['commandId'] == 1, 'arm held preparation')
        command('b', dict(t='load', deck=0, source=str(source), preparation=preparation))
        wait(lambda: report('a')['preparationHeld'] and report('b')['decks'][0]['ready'], 'held received preparation')
        for name in children:
            command(name, dict(t='fixture-tap'))
            wait(lambda: report(name)['recordingReport']['acceptedFrames'] == 1000, 'programme admitted ' + name)
        bank = {k: report('b')['session'][k] for k in ('deckFacts', 'cueFacts', 'gridFacts')}
        close('a')
        wait(lambda: report('b')['session']['authority'] == 'bbbb' and report('b')['session']['peers'] == 0,
             'surviving DJ authority')
        if bank != {k: report('b')['session'][k] for k in bank} or not report('b')['decks'][0]['ready']:
            raise RuntimeError('Closing host damaged the surviving shared bank')
        command('b', dict(t='hold-record-finalization'))
        wait(lambda: report('b')['recordFinalizing'] and report('b')['recordingFinalizerHeld'], 'held recorder finalization')
        close('b')
        if hashlib.sha256(source.read_bytes()).hexdigest() != source_hash:
            raise RuntimeError('Source audio was modified')
        if fingerprint() != original_runtime:
            raise RuntimeError('Runtime changed during acceptance')
        result = dict(status='PASS', scope='Two actual native GUIs and normal window-close; local room, simulated audio IPC; no hardware/WAN',
                      tests=reports, survivingSharedBankAndAuthorityPreserved=True,
                      sourceUnchanged=True, runtimeFiles=original_runtime, audioDeviceOpened=False)
        (out / 'result.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
    except BaseException as exc:
        (out / 'result.json').write_text(json.dumps(dict(status='FAIL', error=str(exc), completed=reports), indent=2), encoding='utf-8')
        raise
    finally:
        for child in children.values():
            if child.poll() is None:
                child.terminate()
            child.wait(timeout=8)
        for owned in handles.values():
            for _, handle in owned:
                kernel.CloseHandle(handle)
        if service:
            service.stdin.close()
            try:
                service.wait(timeout=5)
            except subprocess.TimeoutExpired:
                service.kill()
                service.wait(timeout=5)
        log.close()


if __name__ == '__main__':
    main()
