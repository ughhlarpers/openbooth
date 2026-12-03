"""Exercise MIDI Learn and profile persistence without opening a device."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

parser = argparse.ArgumentParser()
parser.add_argument('--exe', required=True, type=Path)
parser.add_argument('--out', required=True, type=Path)
parser.add_argument('--reload', action='store_true', help='Exercise the learned profile in a fresh app launch')
args = parser.parse_args()
exe, out = args.exe.resolve(strict=True), args.out.resolve()
out.mkdir(parents=True, exist_ok=False)
windows = sys.platform == 'win32'
default_root = Path(os.environ['APPDATA']) if windows else Path.home() / 'Library'
relative_profile = Path('SyzygyNativePreview/midi-v1.json')
default_profile = default_root / relative_profile
env = dict(os.environ)
env.pop('SYZYGY_NATIVE_PREVIEW_HOME', None)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest() if path.exists() else None


def run(arguments, environment):
    subprocess.run([str(exe), *map(str, arguments)], env=environment, check=True, timeout=20,
                   creationflags=subprocess.CREATE_NO_WINDOW if windows else 0)
    return json.loads(Path(arguments[-1]).read_text(encoding='utf-8'))


def verify_picker(report):
    assert report['status'] == 'PASS'
    for key in ('hoverHighlight', 'pickDoesNotChangeControl', 'mappingLearned', 'learnDoesNotChangeControl',
                'mappedControlWorks', 'escapeCancels', 'soundColorPicker',
                'loopSizePicker', 'autoLoopPicker', 'quantizedLoopCatch', 'loopResize', 'loopExit',
                'fxNavigationDuringPick', 'beatJumpLengthPicker', 'pickerInstructionsClearOfControls'):
        assert report[key], key
    assert report['audioDeviceOpened'] is False and report['midiDeviceOpened'] is False


before = digest(default_profile)
# Check the CLI guard before any unconfigured persistence test.
probe = run(['--acceptance-profile-probe', '--midi-picker-test', out / 'probe.json'], env)
assert probe['targetIsAcceptance'] and probe['automaticTestProfile']
assert probe['configuredProfile'] == probe['automaticTestProfile']
assert not Path(probe['automaticTestProfile']).exists()

automatic = run(['--midi-picker-test', out / 'automatic.json'], env)
verify_picker(automatic)
assert automatic['automaticTestProfile'] and not Path(automatic['automaticTestProfile']).exists()
assert digest(default_profile) == before

provided = out / 'provided-profile'
profile_env = {**env, 'SYZYGY_NATIVE_PREVIEW_HOME': str(provided)}
configured = run(['--midi-picker-test', out / 'provided.json'], profile_env)
verify_picker(configured)
assert not configured['automaticTestProfile']
written = provided / relative_profile
written_digest = digest(written)
assert written_digest and digest(default_profile) == before

result = {'status': 'PASS', 'automaticProfileRemoved': True, 'explicitProfileRespected': True,
          'defaultPreviewProfileUnchanged': True, 'hoverHighlight': True, 'soundColorPicker': True,
          'loopSizePicker': True, 'autoLoopPicker': True, 'fxNavigationDuringPick': True, 'beatJumpLengthPicker': True,
          'pickerInstructionsClearOfControls': True,
          'audioDeviceOpened': False, 'physicalMIDI': False}
if args.reload:
    reloaded = run(['--midi-profile-reload-test', out / 'reloaded.json'], profile_env)
    assert reloaded['status'] == 'PASS' and reloaded['savedBindings'] == 6
    assert all(reloaded[key] for key in ('mixerEQ', 'soundColorParameter', 'soundColorSelector', 'loopSize', 'autoLoop', 'beatJumpLength'))
    assert reloaded['audioDeviceOpened'] is False and reloaded['midiDeviceOpened'] is False
    assert digest(written) == written_digest and digest(default_profile) == before
    result['reloadedMappings'] = reloaded['savedBindings']
    result['savedProfileSha256'] = written_digest

(out / 'result.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
print(json.dumps(result, indent=2))
