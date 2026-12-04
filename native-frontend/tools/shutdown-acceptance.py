"""Real GUI normal-close under owned preparation and recorder worker pressure.

Use a device-free audio path and an owned loopback room service.
Inspect WAV bytes AFTER process exit; a pre-close PASS marker is insufficient.
"""
import argparse
import array
import base64
import ctypes
from ctypes.wintypes import FILETIME
import hashlib
import json
import math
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
    parser.add_argument('--source-software', action='store_true',
                        help='Render shared playback with the native source engine and software audio')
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
    kernel.GetProcessTimes.argtypes = [ctypes.c_void_p] + [ctypes.POINTER(FILETIME)] * 4
    kernel.GetProcessTimes.restype = ctypes.c_int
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
        # A surviving orphan's parent PID may have been reused by OpenBooth.
        result = subprocess.run(['powershell.exe', '-NoProfile', '-Command',
                                 'Get-CimInstance Win32_Process | Where-Object CreationDate | '
                                 'Select-Object ProcessId,ParentProcessId,Name,'
                                 '@{n="Started";e={$_.CreationDate.ToFileTimeUtc()}} | ConvertTo-Json -Compress'],
                                capture_output=True, text=True, check=True, timeout=10,
                                creationflags=flags)
        rows = {row['ProcessId']: row for row in json.loads(result.stdout)}
        root_pid = children[name].pid
        if root_pid not in rows:
            raise RuntimeError('Booth exited before helper inventory')
        parents = {root_pid}
        while True:
            found = {pid for pid, row in rows.items() if row['ParentProcessId'] in parents
                     and row['Started'] >= rows[row['ParentProcessId']]['Started']}
            if found <= parents:
                break
            parents |= found
        captured = []
        for pid in parents - {root_pid}:
            # Confirm the PID still denotes the process found in the inventory.
            handle = kernel.OpenProcess(0x00101000, 0, pid)  # SYNCHRONIZE | QUERY_LIMITED_INFORMATION
            if not handle:
                continue
            started, exited, system, user = (FILETIME() for _ in range(4))
            if kernel.GetProcessTimes(handle, *(ctypes.byref(t) for t in (started, exited, system, user))):
                birth = (started.dwHighDateTime << 32) | started.dwLowDateTime
                if abs(birth - rows[pid]['Started']) < 10:  # CIM timestamps have microsecond precision
                    captured.append((pid, handle))
                    continue
            kernel.CloseHandle(handle)
        if not captured:
            raise RuntimeError('No owned helper process handles captured')
        handles[name] = captured

    def audio_after_exit(name, last):
        data = (out / (name + '.wav')).read_bytes()
        if data[:4] != b'RIFF' or data[8:12] != b'WAVE':
            raise RuntimeError('Recording has no finalized WAV header')
        if struct.unpack_from('<I', data, 4)[0] + 8 != len(data):
            raise RuntimeError('Unfinalized RIFF size after process exit')
        chunks, offset = {}, 12
        while offset + 8 <= len(data):
            tag, length = struct.unpack_from('<4sI', data, offset)
            if offset + 8 + length > len(data):
                raise RuntimeError('WAV chunk extends past the end of the file')
            chunks[tag] = data[offset + 8:offset + 8 + length]
            offset += 8 + length + (length & 1)
        if args.source_software:
            encoding, channels, rate, _, alignment, bits = struct.unpack_from('<HHIIHH', chunks[b'fmt '])
            float_encoding = encoding == 3 or (encoding == 0xfffe and chunks[b'fmt '][24:26] == b'\x03\0')
            if not float_encoding or (channels, rate, alignment, bits) != (2, 48000, 8, 32):
                raise RuntimeError('Expected native stereo Float32 programme')
            payload = chunks[b'data']
            frames, remainder = divmod(len(payload), alignment)
            recorder = last['recordingReport']
            if (remainder or frames < recorder['acceptedFrames'] or recorder['status'] != 'PASS' or
                    recorder['rejectedFrames'] or recorder['takeIncomplete'] or
                    (last['recordFinalizing'] and frames != recorder['acceptedFrames'])):
                raise RuntimeError('Close did not preserve the accepted programme frames')
            tail_frames = rate // 5
            if frames < tail_frames:
                raise RuntimeError('Programme is too short to verify the last 200 ms')
            tail = array.array('f', payload[-tail_frames * alignment:])
            rms = [math.sqrt(math.fsum(sample * sample for sample in tail[channel::2]) / tail_frames)
                   for channel in (0, 1)]
            if not all(math.isfinite(level) and level > .01 for level in rms):
                raise RuntimeError('No stereo programme at the end of the close recording')
            return dict(frames=frames, rate=rate, acceptedAtClose=recorder['acceptedFrames'],
                        tailRms=rms, finalRiffLength=len(data), sha256=hashlib.sha256(data).hexdigest())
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
        if (last['status'] != 'CLOSING' or last['engineSimulation'] != (not args.source_software) or
                last['sourceSoftware'] != args.source_software or last['audioDeviceOpened']):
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
                             recording=audio_after_exit(name, last))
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
                          peer=name * 4, name=name, sharedTracks=True, sourceSoftware=args.source_software,
                          deviceFreeIpc=not args.source_software, durationMs=60000)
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
        source_hashes = {source: hashlib.sha256(source.read_bytes()).hexdigest()}
        preparation = dict(prepared=True, bpm=120., firstBeatSec=.25, title='Shutdown fixture',
                           variable=False, beats=[], hotCues=[dict(hotCue=1, timeSec=.5, comment='Retained')],
                           threeBand=base64.b64encode(bytes([30, 60, 90]) * 100).decode(), rgb='')
        if args.source_software:
            programme = out / 'programme.wav'
            tones = array.array('h')
            for i in range(24000 * 30):
                tones.extend(int(10000 * math.sin(2 * math.pi * hz * i / 24000)) for hz in (440, 660))
            with wave.open(str(programme), 'wb') as stream:
                stream.setparams((2, 2, 24000, 0, 'NONE', ''))
                stream.writeframes(tones.tobytes())
            source_hashes[programme] = hashlib.sha256(programme.read_bytes()).hexdigest()
            command('b', dict(t='load', deck=0, source=str(programme), preparation=preparation))
            wait(lambda: all(report(n)['decks'][0]['ready'] for n in children), 'programme loaded')
            command('b', dict(t='ui-control', path='ch0.fader', value=1.0))
            command('b', dict(t='play', deck=0))
            wait(lambda: all(report(n)['decks'][0]['nativePlaying'] for n in children), 'programme playing')
        held_deck = 1 if args.source_software else 0
        command('a', dict(t='hold-shared-preparation', deck=held_deck))
        wait(lambda: report('a')['commandId'] == len(commands['a']), 'arm held preparation')
        command('b', dict(t='load', deck=held_deck, source=str(source), preparation=preparation))
        wait(lambda: report('a')['preparationHeld'] and report('b')['decks'][held_deck]['ready'], 'held received preparation')
        if not args.source_software:
            for name in children:
                command(name, dict(t='fixture-tap'))
                wait(lambda: report(name)['recordingReport']['acceptedFrames'] == 1000, 'programme admitted ' + name)
        bank = {k: report('b')['session'][k] for k in ('deckFacts', 'cueFacts', 'gridFacts')}
        close('a')
        wait(lambda: report('b')['session']['authority'] == 'bbbb' and report('b')['session']['peers'] == 0,
             'surviving DJ authority')
        if bank != {k: report('b')['session'][k] for k in bank} or not report('b')['decks'][0]['ready']:
            raise RuntimeError('Closing host damaged the surviving shared bank')
        if args.source_software:
            position = report('b')['decks'][0]['position']
            wait(lambda: report('b')['decks'][0]['nativePlaying'] and
                 report('b')['decks'][0]['position'] > position + .25, 'surviving programme advancing')
        command('b', dict(t='hold-record-finalization'))
        wait(lambda: report('b')['recordFinalizing'] and report('b')['recordingFinalizerHeld'], 'held recorder finalization')
        close('b')
        if any(hashlib.sha256(path.read_bytes()).hexdigest() != digest for path, digest in source_hashes.items()):
            raise RuntimeError('Source audio was modified')
        if fingerprint() != original_runtime:
            raise RuntimeError('Runtime changed during acceptance')
        audio_path = 'source engine with software audio' if args.source_software else 'simulated audio IPC'
        result = dict(status='PASS', scope=f'Two actual native GUIs and normal window-close; local room, {audio_path}; no hardware/WAN',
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
