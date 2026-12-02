"""Two real native GUIs / local room service / explicit device-free engine IPC.

Exercises real load/transfer/readiness and journals, not native DSP or timing.
"""
import argparse
import array
import base64
import hashlib
import json
import os
from pathlib import Path
import subprocess
import time
import wave
from collection_fixture import write_fixture

p = argparse.ArgumentParser()
p.add_argument('--exe', type=Path, required=True)
p.add_argument('--out', type=Path, required=True)
a = p.parse_args()
exe = a.exe.resolve(strict=True)
out = a.out.resolve()
out.mkdir(parents=True, exist_ok=False)
root = Path(__file__).resolve().parents[2]
flags = getattr(subprocess, 'CREATE_NO_WINDOW', 0)
runtime = {f.relative_to(exe.parent).as_posix(): hashlib.sha256(f.read_bytes()).hexdigest()
           for f in exe.parent.rglob('*') if f.is_file()}
clients, commands, evidence = {}, {}, {}
service_log = (out / 'service.log').open('w', encoding='utf-8')
service = subprocess.Popen([str(exe.parent / 'node.exe'),
                           str(root / 'native-frontend/tools/room-test-service.mjs')],
                          stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=service_log, text=True, creationflags=flags)

def report(name):
    # The existing app probe publishes with a short exclusive file write.
    # Retry that publication race; never treat it as a lost session/engine.
    end = time.monotonic() + 2
    while True:
        try:
            return json.loads((out / f'{name}.json').read_text(encoding='utf-8'))
        except (FileNotFoundError, PermissionError, json.JSONDecodeError):
            if time.monotonic() >= end:
                raise
            time.sleep(.005)

def wait(predicate, label, seconds=16):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        for name, child in clients.items():
            if child.poll() is not None:
                raise RuntimeError(f'{name} exited while waiting for {label}: {child.returncode}')
        try:
            result = predicate()
            if result:
                return result
        except (FileNotFoundError, PermissionError, json.JSONDecodeError):
            pass
        time.sleep(.03)
    raise RuntimeError(f'Timed out: {label}')

def command(name, data):
    rows = commands[name]
    rows.append({'id': len(rows) + 1, 'command': data})
    path = out / f'{name}.commands.json'
    tmp = path.with_suffix('.tmp')
    tmp.write_text(json.dumps(rows), encoding='utf-8')
    wait(lambda: replace(tmp, path), 'command publication', 2)

def replace(source, target):
    os.replace(source, target)
    return True

def mark(label):
    evidence[label] = {n: report(n) for n in clients}
    (out / 'evidence.json').write_text(json.dumps(evidence, indent=2), encoding='utf-8')
    print('PASS', label, flush=True)

def journals(name):
    s = report(name)['session']
    return {k: s[k] for k in ('facts', 'deckFacts', 'cueFacts', 'gridFacts')}

def ready(name):
    r = report(name)
    return r['audioReady'] and all(d['ready'] for d in r['decks'])

def controls(name):
    return {c['path']: c['value'] for c in report(name)['session']['controls']}

try:
    url = json.loads(service.stdout.readline())['url']
    if not url.startswith(('ws://127.0.0.1:', 'http://127.0.0.1:')):
        raise RuntimeError('Refusing non-loopback acceptance service')
    for name, mode in [('a', 'host'), ('b', 'join')]:
        code = report('a')['session']['room'] if name == 'b' else None
        config = out / f'{name}.config.json'
        config.write_text(json.dumps(dict(service=url, mode=mode, code=code, peer=name * 4,
                                         name=name, sharedTracks=True, deviceFreeIpc=True,
                                         durationMs=60000)), encoding='utf-8')
        commands[name] = []
        clients[name] = subprocess.Popen([str(exe), '--shared-mixer-probe', str(config),
                                          str(out / f'{name}.json')], creationflags=flags,
                                         env={**os.environ, 'SYZYGY_NATIVE_PREVIEW_HOME': str(out / f'{name}-profile')})
        wait(lambda: report(name)['audioReady'] and report(name)['session']['phase'] == 'joined', 'join ' + name)
    wait(lambda: report('b')['session']['clockSynced'] and report('a')['session']['compatiblePeers'] == 1, 'compatibility')
    command('b', dict(t='simulate-receive-failure', deck=3))
    wait(lambda: report('b')['commandId'] == len(commands['b']), 'receive fault armed')
    for i in range(4):
        source = out / f'track-{i}.wav'
        pcm = array.array('h', [1000 + i * 100, -2000 - i * 100] * (8000 * 30))
        with wave.open(str(source), 'wb') as f:
            f.setnchannels(2)
            f.setsampwidth(2)
            f.setframerate(8000)
            f.writeframes(pcm.tobytes())
        preparation = dict(prepared=True, bpm=120., firstBeatSec=.25, key='6A',
                           title=f'Recovery fixture {i}', variable=False, beats=[],
                           threeBand=base64.b64encode(bytes([30, 60, 90]) * 100).decode(), rgb='',
                           hotCues=[dict(hotCue=1, timeSec=1.25, comment='Intro')])
        command('a', dict(t='load', deck=i, source=str(source), preparation=preparation))
    wait(lambda: ready('a') and all(d['ready'] for d in report('b')['decks'][:3])
         and any(e.get('operation') == 'receive' for e in report('b')['transferEvents']), 'recipient failure observed', 25)
    mark('recipientTransferFailureObserved')
    if not report('b')['decks'][3]['retryVisible']:
        raise RuntimeError('Recipient failure left no retry action')
    command('b', dict(t='capture-booth'))
    wait(lambda: (out / 'b-booth.png').is_file() and report('b')['commandId'] == len(commands['b']), 'retry affordance snapshot')
    before_retry = journals('b')
    command('b', dict(t='retry-transfer', deck=3))
    wait(lambda: ready('b') and not report('b')['decks'][3]['retryVisible'], 'recipient retry readiness')
    if journals('b') != before_retry:
        raise RuntimeError('Retry receiving a track changed the shared bank')
    mark('recipientRetryPreservesSharedBank')
    wait(lambda: ready('a') and ready('b'), 'four shared tracks', 25)
    mark('fourSharedTracksReady')
    def tempo_command(kind, **options):
        command('a', dict(t=kind, **options))
        wait(lambda: report('a')['commandId'] == len(commands['a']), 'tempo action processed')
    def rates_converged(value):
        return all(abs(report(n)['decks'][0]['nominalRate'] - value) < .0001 for n in clients)
    tempo_command('midi-axis', target='d0@cdj-3000x:tempo', mode='absolute', value=127)
    wait(lambda: rates_converged(1.1), 'both booths at 110 percent')
    tempo_command('midi-button', target='d0@cdj-3000x:temporange')
    wait(lambda: rates_converged(1.16), 'both booths at 116 percent after range change')
    if '16%' not in report('a')['decks'][0]['pitchRange'] or '10%' not in report('b')['decks'][0]['pitchRange']:
        raise RuntimeError('Local fader range leaked to the remote booth')
    tempo_command('midi-button', target='d0@cdj-3000x:temporeset')
    wait(lambda: rates_converged(1.) and report('a')['decks'][0]['tempoReset'], 'both booths at original tempo')
    if report('b')['decks'][0]['tempoReset']:
        raise RuntimeError('Local reset latch leaked to the remote booth')
    tempo_command('midi-button', target='d0@cdj-3000x:temporeset')
    wait(lambda: rates_converged(1.16) and not report('a')['decks'][0]['tempoReset'], 'both booths recall fader')
    mark('tempoRangeAndResetShareEffectiveRate')
    command('a', dict(t='rate', deck=0, value=1.))
    wait(lambda: rates_converged(1.), 'restore reference tempo')

    def loop_button(driver, action):
        command(driver, dict(t='midi-button', target=f'd1@cdj-3000x:{action}'))
    def loops_match(beats, start=None, active=True):
        for n in clients:
            loop = report(n)['decks'][1]['loopAtNow']
            if not loop or loop['active'] != active or abs(loop['beats'] - beats) > 1e-7:
                return False
            if start is not None and (abs(loop['start'] - start) > 1e-7
                                      or abs(loop['end'] - start - beats * .5) > 1e-7):
                return False
        return True

    loop_button('a', 'beatloop4')
    wait(lambda: loops_match(4.), '4-beat loop active in both booths')
    loop_anchor = report('a')['decks'][1]['loopAtNow']['start']
    before = {n: report(n)['decks'][1]['transportAtNow'] for n in clients}
    for driver, action, beats, active in (
        ('b', 'beatloop4', 2., True), ('a', 'beatloop8', 4., True),
        ('b', 'screen/loop=0.75', .75, True), ('a', 'reloop', .75, False),
        ('b', 'reloop', .75, True),
    ):
        loop_button(driver, action)
        wait(lambda: loops_match(beats, loop_anchor, active), 'shared loop action ' + action)
    if any(report(n)['decks'][1]['transportAtNow'] != before[n] for n in clients):
        raise RuntimeError('Paused loop size controls authored a replacement transport')
    mark('cdjBeatLoopControlsPreserveSharedAnchor')
    loop_button('a', 'reloop')
    wait(lambda: loops_match(.75, loop_anchor, False), 'exit after loop acceptance')
    command('a', dict(t='quantize', deck=1, on=True))
    wait(lambda: all(1 <= controls(n).get('deck1.quantize', 0) <= 6 for n in clients), 'shared loop quantize ready')
    command('a', dict(t='seek', deck=1, position=2.43))
    wait(lambda: all(abs(report(n)['decks'][1]['uiPosition'] - 2.43) < .005 for n in clients),
         'shared playhead at fractional loop test position')
    loop_button('b', 'screen/loop=0.25')
    wait(lambda: loops_match(.25, 2.375), 'quarter-beat loop snaps on its own subdivision')
    mark('fixedFractionalLoopQuantizesOnBothBooths')
    command('a', dict(t='play', deck=1))
    wait(lambda: all(report(n)['decks'][1]['nativePlaying'] for n in clients), 'both looping decks playing')
    def jump_loop(driver, action, delta, target):
        anchor = report(driver)['decks'][1]['transportAtNow']
        loop_button(driver, action)
        wait(lambda: loops_match(.25, target), 'fixed jump moves active loop on both booths')
        for n in clients:
            deck = report(n)['decks'][1]
            fact = deck['loopAtNow']
            placement = fact['placement']
            expected = anchor['pos'] + (fact['at'] - anchor['at']) * anchor['rate'] / 1000 + delta
            if not deck['nativePlaying'] or not placement['playing'] or not placement['seamless']:
                raise RuntimeError('Active loop jump interrupted playback')
            if abs(placement['pos'] - expected) > .002:
                raise RuntimeError(f'Loop and playhead did not move by the same amount: {placement["pos"]} vs {expected}')
    jump_loop('b', 'screen/jump=0.5', .25, 2.625)
    jump_loop('a', 'screen/jump=-0.5', -.25, 2.375)
    mark('fixedBeatJumpsMoveActiveSharedLoopAndPlayhead')
    command('a', dict(t='play', deck=1))
    wait(lambda: all(not report(n)['decks'][1]['nativePlaying'] for n in clients), 'pause after fixed jumps')
    loop_button('a', 'reloop')
    wait(lambda: loops_match(.25, 2.375, False), 'exit after fractional loop acceptance')
    def set_vinyl(driver, deck, on):
        command(driver, dict(t='midi-button', target=f'd{deck % 2}@cdj-3000x:jogmode/toggle', upperBank=deck >= 2))
        path = f'deck{deck}.jogMode'
        wait(lambda: all(controls(n).get(path) == int(on) for n in clients), f'shared {path}={int(on)}')
        wait(lambda: all(report(n)['decks'][deck]['vinyl'] == on for n in clients), 'visible VINYL switches')
    set_vinyl('a', 0, False)
    set_vinyl('b', 3, False)
    set_vinyl('b', 0, True)
    if any([d['vinyl'] for d in report(n)['decks']] != [True, True, True, False] for n in clients):
        raise RuntimeError('Jog mode crossed decks')
    mark('bidirectionalSharedJogModes')
    command('a', dict(t='unload', deck=3))
    wait(lambda: all(not report(n)['decks'][3]['identity'] for n in clients), 'unload before preparation fault')
    command('b', dict(t='fail-shared-preparation', deck=3))
    command('a', dict(t='load', deck=3, source=str(out / 'track-3.wav'), preparation=preparation))
    wait(lambda: report('b')['decks'][3]['retryVisible'] and 'Shared preparation failed:' in report('b')['decks'][3]['status'], 'real received copy failure')
    prior_preparation = journals('b')
    mark('receivedPreparationFailureObserved')
    command('b', dict(t='retry-transfer', deck=3))
    wait(lambda: ready('b') and not report('b')['decks'][3]['retryVisible'], 'received preparation retry')
    if journals('b') != prior_preparation:
        raise RuntimeError('Received preparation retry changed shared bank')
    mark('receivedPreparationRetryPreservesBank')
    command('a', dict(t='unload', deck=3))
    wait(lambda: all(not report(n)['decks'][3]['identity'] for n in clients) and report('b')['sharedAssetCount'] == 3, 'retire prepared asset before hold')
    command('b', dict(t='hold-shared-preparation', deck=3))
    command('a', dict(t='load', deck=3, source=str(out / 'track-3.wav'), preparation=preparation))
    wait(lambda: report('b')['preparationHeld'], 'old received preparation held')
    # Browsing must not sit behind a long decoder/analysis job. Keep the
    # preparation held throughout this check; completion cannot fake success.
    library_fixture = write_fixture(out / 'held-collection', out / 'track-0.wav')
    library_hash = hashlib.sha256(library_fixture.read_bytes()).hexdigest()
    command('b', dict(t='library-ui', action='source', root=str(library_fixture)))
    wait(lambda: report('b')['libraryState']['tracks'] == 2
         and not report('b')['libraryState']['reading'], 'library read during held preparation', 5)
    if not report('b')['preparationHeld']:
        raise RuntimeError('Preparation finished before independent library read')
    if hashlib.sha256(library_fixture.read_bytes()).hexdigest() != library_hash:
        raise RuntimeError('Library browsing modified the collection')
    mark('libraryReadableDuringHeldPreparation')
    old_key = report('a')['decks'][3]['identity'] + ':' + report('a')['decks'][3]['analysisHash']
    old_callbacks = report('b')['preparationCallbacks']
    command('a', dict(t='unload', deck=3))
    wait(lambda: all(not report(n)['decks'][3]['identity'] for n in clients) and report('b')['sharedAssetCount'] == 3, 'cancel held preparation')
    command('a', dict(t='load', deck=3, source=str(out / 'track-3.wav'), preparation=preparation))
    wait(lambda: ready('a') and report('b')['sharedAssetCount'] == 4, 'new same-key preparation queued')
    new_key = report('a')['decks'][3]['identity'] + ':' + report('a')['decks'][3]['analysisHash']
    if old_key != new_key:
        raise RuntimeError('Race fixture did not recreate the same asset revision')
    prior_preparation = journals('b')
    command('b', dict(t='release-shared-preparation'))
    wait(lambda: report('b')['preparationCallbacks'] >= old_callbacks + 2, 'old cancelled completion delivered')
    wait(lambda: ready('b') or report('b')['decks'][3]['retryVisible'], 'new preparation upload result')
    mark('cancelledPreparationCompletionObserved')
    if report('b')['decks'][3]['retryVisible'] or not ready('b') or report('b')['decks'][3]['metadataTooltip']:
        raise RuntimeError('Old cancelled preparation poisoned the new same-key asset')
    if journals('b') != prior_preparation:
        raise RuntimeError('Old completion changed shared journals')
    mark('newPreparationRejectsOldCompletion')
    command('b', dict(t='grid-edit', deck=0, grid=dict(bpm=122., origin=.375, variable=False)))
    command('b', dict(t='cue-edit', deck=0, slot=0, cue=dict(timeSec=2.5, comment='Edited shared bank', color=dict(r=30, g=180, b=220))))
    wait(lambda: all(report(n)['decks'][0]['gridBpm'] == 122.
                     and report(n)['decks'][0]['cueBank'][0]['timeSec'] == 2.5 for n in clients), 'edited shared bank before failed load')
    # A local preparation failure must not replace the authoritative room load
    # or keep this participant permanently in the optimistic loading state.
    prior = journals('a')
    identity = report('a')['decks'][0]['identity']
    command('a', dict(t='load', deck=0, source=str(out / 'missing-track.wav'), preparation=preparation))
    wait(lambda: bool(report('a')['decks'][0]['status'])
         and report('a')['decks'][0]['status'] != 'Preparing track in background...', 'failed preparation result')
    mark('failedLocalReplacementObserved')
    wait(lambda: ready('a') and not report('a')['decks'][0]['localPreparing']
         and report('a')['decks'][0]['identity'] == identity, 'previous shared track restored after failed replacement', 4)
    if journals('a') != prior or journals('b') != prior:
        raise RuntimeError('Rejected local input changed the shared deck bank')
    if report('a')['decks'][0]['gridBpm'] != 122. or report('a')['decks'][0]['cueBank'][0]['timeSec'] != 2.5:
        raise RuntimeError('Restoration displayed original preparation instead of current shared edits')
    failure = report('a')['decks'][0]
    if not failure['metadata'].startswith('Load failed | previous shared track restored') or not failure['metadataTooltip']:
        raise RuntimeError('Restored track hid the rejected-input error')
    mark('failedReplacementRestoresSharedTrack')
    command('a', dict(t='load', deck=0, source=str(out / 'track-0.wav'), preparation=preparation))
    wait(lambda: ready('a') and not report('a')['decks'][0]['localPreparing'], 'retry same shared audio')
    if journals('a') != prior:
        raise RuntimeError('Retry of the same active shared track replaced shared metadata')
    wait(lambda: not report('a')['decks'][0]['metadataTooltip']
         and not report('a')['decks'][0]['metadata'].startswith('Load failed'), 'successful retry clears load error')
    mark('sameTrackRetryPreservesSharedBank')
    prior = journals('a')
    identity = report('a')['decks'][0]['identity']
    replacement = out / 'registration-replacement.wav'
    with wave.open(str(replacement), 'wb') as f:
        f.setnchannels(2)
        f.setsampwidth(2)
        f.setframerate(8000)
        f.writeframes(array.array('h', [3100, -3700] * (8000 * 30)).tobytes())
    command('a', dict(t='simulate-registration-failure', deck=0))
    command('a', dict(t='load', deck=0, source=str(replacement), preparation=preparation))
    wait(lambda: any(e['t'] == 'track-error' for e in report('a')['transferEvents']), 'real registration rejection')
    rejected = next(e for e in report('a')['transferEvents'] if e['t'] == 'track-error')
    if rejected.get('operation') != 'register' or not rejected.get('requestId') or not rejected.get('analysisHash'):
        raise RuntimeError('Helper dropped registration attempt correlation')
    mark('registrationRejected')
    wait(lambda: ready('a') and not report('a')['decks'][0]['localPreparing']
         and report('a')['decks'][0]['identity'] == identity, 'registration failure restores previous shared track', 4)
    if journals('a') != prior or journals('b') != prior:
        raise RuntimeError('Rejected registration mutated the active shared bank')
    if report('a')['pendingPublications'] != 0 or report('a')['sharedAssetCount'] != 4:
        raise RuntimeError('Failed registration retained an unused publication/PCM asset')
    mark('registrationFailureRestoresSharedTrack')
    command('a', dict(t='simulate-registration-replay', deck=0, event=rejected))
    command('a', dict(t='load', deck=0, source=str(replacement), preparation=preparation))
    replacement_id = hashlib.sha256(replacement.read_bytes()).hexdigest()
    wait(lambda: ready('a') and ready('b') and all(report(n)['decks'][0]['identity'] == replacement_id for n in clients), 'retry after registration failure')
    accepted = [e for e in report('a')['transferEvents'] if e['t'] == 'track-registered' and e['identity'] == replacement_id]
    if not accepted or accepted[-1].get('requestId') == rejected['requestId'] or accepted[-1]['analysisHash'] != rejected['analysisHash']:
        raise RuntimeError('Retry did not use a new attempt for the same analysis revision')
    mark('registrationRetrySucceeds')
    after_retry = journals('a')
    command('a', dict(t='simulate-track-event', event=rejected))
    command('a', dict(t='simulate-track-event', event=dict(t='track-registered', identity=rejected['identity'], analysisHash=rejected['analysisHash'], requestId=rejected['requestId'])))
    wait(lambda: report('a')['commandId'] == len(commands['a']), 'old registration replies consumed')
    if journals('a') != after_retry or not ready('a') or report('a')['decks'][0]['metadataTooltip']:
        raise RuntimeError('Obsolete registration response poisoned the successful retry')
    mark('staleRegistrationRepliesIgnored')
    command('a', dict(t='ui-control', path='ch0.fader', value=.63))
    command('b', dict(t='grid-edit', deck=0, grid=dict(bpm=123., origin=.3, variable=False)))
    command('a', dict(t='monitor', field='cue', deck=0, on=True))
    command('b', dict(t='monitor', field='cue', deck=1, on=True))
    wait(lambda: all(controls(n).get('ch0.fader') == .63 and report(n)['decks'][0]['gridBpm'] == 123. for n in clients), 'shared controls')
    wait(lambda: report('a')['privateCue'] == [True, False, False, False] and report('b')['privateCue'] == [False, True, False, False], 'private cues')
    for failed, survivor, value, bpm, cue in [('b', 'a', .42, 126., 2.75), ('a', 'b', .31, 127., 4.25)]:
        command(survivor, dict(t='play', deck=0))
        wait(lambda: all(report(n)['decks'][0]['nativePlaying'] for n in clients), 'shared PLAY before failure')
        mark('beforeEngineFailure-' + failed)
        before = journals(failed)
        identities = [d['identity'] for d in report(failed)['decks']]
        authority = report(survivor)['session']['authority']
        command(failed, dict(t='simulate-engine-failure'))
        wait(lambda: not report(failed)['audioReady'] and not report(failed)['engineRunning'], 'unexpected child EOF')
        wait(lambda: report(failed)['recordingReport'].get('sourceInterrupted') is True, 'incomplete recording report')
        if journals(failed) != before or [d['identity'] for d in report(failed)['decks']] != identities:
            raise RuntimeError('Engine EOF mutated authoritative shared state or removed tracks')
        if report(survivor)['session']['authority'] != authority or report(failed)['session']['phase'] != 'joined':
            raise RuntimeError('Audio-engine failure disrupted room membership or authority')
        mark('failedEngineRetainsSharedState-' + failed)
        command(survivor, dict(t='ui-control', path='ch0.fader', value=value))
        command(survivor, dict(t='grid-edit', deck=0, grid=dict(bpm=bpm, origin=.4, variable=False)))
        command(survivor, dict(t='cue-edit', deck=0, slot=0, cue=dict(timeSec=cue, comment='During engine outage', color=dict(r=30, g=180, b=220))))
        wait(lambda: all(controls(n).get('ch0.fader') == value and report(n)['decks'][0]['gridBpm'] == bpm
                         and report(n)['decks'][0]['cueBank'][0]['timeSec'] == cue for n in clients), 'remote edits during engine outage')
        mark('remoteEditsWhileEngineStopped-' + failed)
        command(failed, dict(t='restart-audio'))
        wait(lambda: ready(failed) and report(failed)['nativeRenderClockReady'] and report(failed)['decks'][0]['nativePlaying'], 'engine restart/four deck readiness/PLAY')
        if [d['identity'] for d in report(failed)['decks']] != identities:
            raise RuntimeError('Restart replaced loaded shared tracks')
        wait(lambda: journals('a') == journals('b'), 'retained state convergence')
        if report('a')['privateCue'] != [True, False, False, False] or report('b')['privateCue'] != [False, True, False, False]:
            raise RuntimeError('Restart changed private CUE selection')
        command(survivor, dict(t='play', deck=0))
        wait(lambda: all(not report(n)['decks'][0]['nativePlaying'] for n in clients), 'shared PAUSE after recovery')
        command(survivor, dict(t='seek', deck=0, position=3.5))
        wait(lambda: all(abs(report(n)['decks'][0]['position'] - 3.5) < .001 for n in clients), 'shared transport after recovery')
        mark('recoveredSharedBooth-' + failed)
    # The guest returns with an obsolete local switch. Only the room snapshot
    # can restore the two changes made by the new host during the absence.
    code = report('a')['session']['room']
    command('a', dict(t='handoff', peer='bbbb'))
    wait(lambda: all(report(n)['session']['authority'] == 'bbbb' for n in clients), 'authority handoff')
    wait(lambda: all(report(n)['decks'][3]['vinyl'] is False for n in clients), 'CDJ survives handoff')
    wait(lambda: report('a')['session']['clockSettled'], 'former host synchronized as a follower')
    command('a', dict(t='leave-room'))
    wait(lambda: report('a')['session']['phase'] == 'offline' and report('b')['session']['peers'] == 0, 'original host left')
    for target in ('d1@cdj-3000x:jogmode/toggle', 'd0@cdj-3000x:jogmode/toggle'):
        command('b', dict(t='midi-button', target=target, upperBank=True))
    wait(lambda: controls('b').get('deck3.jogMode') == 1 and controls('b').get('deck2.jogMode') == 0, 'edits during absence')
    command('a', dict(t='enter-room', config=dict(service=url, mode='join', code=code, peer='aaaa', name='a', sharedTracks=True)))
    wait(lambda: report('a')['session']['phase'] == 'joined' and ready('a') and
         all([d['vinyl'] for d in report(n)['decks']] == [True, True, False, True] for n in clients),
         'winning jog modes restored after rejoin')
    mark('jogModeSnapshotAfterHostHandoff')
    # Collect final commands from the normally stopped device-free children.
    for n in clients:
        command(n, dict(t='audio-stop'))
    for n in clients:
        trace = out / f'{n}.ipc.json'
        wait(lambda: trace.is_file() and not report(n)['engineRunning'], 'complete native command trace')
        messages = json.loads(trace.read_text(encoding='utf-8'))['messages']
        for i, cdj in enumerate((False, False, True, False)):
            changes = [m for m in messages if m.get('t') == 'jogmode' and m.get('deck') == i]
            if not changes or changes[-1]['cdj'] is not cdj:
                raise RuntimeError(f'{n} native child diverged on deck {i}')
    mark('nativeJogCommandsAfterRestartAndRejoin')
    after = {f.relative_to(exe.parent).as_posix(): hashlib.sha256(f.read_bytes()).hexdigest()
             for f in exe.parent.rglob('*') if f.is_file()}
    if runtime != after:
        raise RuntimeError('Runtime changed during acceptance')
    if any(not report(n)['engineSimulation'] or report(n)['audioDeviceOpened'] for n in clients):
        raise RuntimeError('Device-free guard failure')
    result = dict(status='PASS', scope='Two actual native GUIs, real loopback room/track transfer, simulated engine IPC; not DSP/timing/audio/CUE sound or WAN',
                  runtimeFiles=runtime, checks=list(evidence), service=url, audioDeviceOpened=False)
    (out / 'result.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
except BaseException as e:
    (out / 'result.json').write_text(json.dumps(dict(status='FAIL', error=str(e), checks=list(evidence)), indent=2), encoding='utf-8')
    raise
finally:
    for child in clients.values():
        if child.poll() is None:
            child.terminate()
        child.wait(timeout=8)
    service.stdin.close()
    try:
        service.wait(timeout=5)
    except subprocess.TimeoutExpired:
        service.kill()
        service.wait(timeout=5)
    service_log.close()
