"""Focused regression for build-evidence digest handling in the identity scanner."""
import json
import pathlib
import subprocess
import sys
import tempfile
import unittest

SCANNER = pathlib.Path(__file__).with_name('check-source-identity.py')
LABEL = 'abc'
DIGEST = LABEL + '0' * 61
CLEAN = '0' * 64


class IdentityDigestMapTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.base = pathlib.Path(self.tmp.name)
        self.policy = self.base / 'policy.json'
        self.policy.write_text(json.dumps({'version': 1, 'excludedLabels': [LABEL]}), encoding='utf-8')
        self.root = self.base / 'root'
        self.root.mkdir()

    def tearDown(self):
        self.tmp.cleanup()

    def scan(self):
        out = self.base / 'result.json'
        process = subprocess.run(
            [sys.executable, str(SCANNER), '--root', str(self.root), '--policy', str(self.policy), '--out', str(out)],
            capture_output=True, text=True)
        return process, json.loads(out.read_text(encoding='utf-8'))

    def test_digest_map_values_are_ignored_but_keys_and_other_fields_are_scanned(self):
        evidence = {
            'sourceFiles': {'allowed/track.js': DIGEST, 'malformed/track.js': LABEL + '-not-a-digest', 'newline/track.js': DIGEST + '\n'},
            'files': {'allowed/track.js': DIGEST, LABEL + '/track.js': CLEAN, 'allowed/upper.js': DIGEST.upper()},
            'analysisWorkerSHA256': DIGEST,
            'stage': LABEL + ' build',
            'sourceIdentity': {'status': 'PASS'},
        }
        (self.root / 'build-evidence.json').write_text(json.dumps(evidence), encoding='utf-8')
        (self.root / 'notes.txt').write_text(LABEL + '\n', encoding='utf-8')
        (self.root / 'broken').mkdir()
        (self.root / 'broken' / 'build-evidence.json').write_text('{"stage":"' + LABEL + '"', encoding='utf-8')

        process, data = self.scan()
        self.assertEqual(process.returncode, 1)
        self.assertEqual(data['status'], 'FAIL')
        fields = {row['field'] for row in data['matches'] if 'field' in row}
        files = {row['file'] for row in data['matches']}
        self.assertIn('files.' + LABEL + '/track.js', fields)
        self.assertIn('sourceFiles.malformed/track.js', fields)
        self.assertIn('sourceFiles.newline/track.js', fields)
        self.assertIn('analysisWorkerSHA256', fields)
        self.assertIn('stage', fields)
        self.assertIn('notes.txt', files)
        self.assertIn('broken/build-evidence.json', files)
        self.assertNotIn('sourceFiles.allowed/track.js', fields)
        self.assertNotIn('files.allowed/track.js', fields)
        self.assertNotIn('files.allowed/upper.js', fields)

    def test_empty_key_wrapper_does_not_exempt_nested_digest_maps(self):
        evidence = {
            'sourceFiles': {'root.js': DIGEST},
            '': {'files': {'files/nested.js': DIGEST}, 'sourceFiles': {'files/nested2.js': DIGEST}},
        }
        (self.root / 'build-evidence.json').write_text(json.dumps(evidence), encoding='utf-8')

        process, data = self.scan()
        self.assertEqual(process.returncode, 1)
        fields = {row['field'] for row in data['matches'] if 'field' in row}
        self.assertIn('files.files/nested.js', fields)
        self.assertIn('sourceFiles.files/nested2.js', fields)
        self.assertNotIn('sourceFiles.root.js', fields)

    def test_nonstandard_constants_fall_back_to_raw_scan(self):
        for index, constant in enumerate(['NaN', 'Infinity', '-Infinity']):
            folder = self.root / f'constant-{index}'
            folder.mkdir()
            (folder / 'build-evidence.json').write_text(
                '{"sourceFiles":{"allowed/track.js":"' + DIGEST + '"},"stage":' + constant + '}',
                encoding='utf-8')

        process, data = self.scan()
        self.assertEqual(process.returncode, 1)
        files = {row['file']: row for row in data['matches']}
        for index in range(3):
            name = f'constant-{index}/build-evidence.json'
            self.assertIn(name, files)
            self.assertIn('lines', files[name])

    def test_duplicate_keys_fall_back_to_raw_scan(self):
        (self.root / 'duplicate').mkdir()
        (self.root / 'duplicate' / 'build-evidence.json').write_text(
            '{"stage":"' + LABEL + '","stage":"clean","sourceFiles":{"allowed/track.js":"' + DIGEST + '"}}',
            encoding='utf-8')

        process, data = self.scan()
        self.assertEqual(process.returncode, 1)
        files = {row['file']: row for row in data['matches']}
        self.assertIn('duplicate/build-evidence.json', files)
        self.assertIn('lines', files['duplicate/build-evidence.json'])


    def test_valid_digest_maps_with_clean_text_pass(self):
        evidence = {
            'sourceFiles': {'allowed/track.js': DIGEST},
            'files': {'allowed/track.js': DIGEST},
            'stage': 'clean build',
            'sourceIdentity': {'status': 'PASS'},
        }
        (self.root / 'build-evidence.json').write_text(json.dumps(evidence), encoding='utf-8')
        (self.root / 'notes.txt').write_text('clean\n', encoding='utf-8')

        process, data = self.scan()
        self.assertEqual(process.returncode, 0)
        self.assertEqual(data['status'], 'PASS')
        self.assertEqual(data['matches'], [])


if __name__ == '__main__':
    unittest.main()
