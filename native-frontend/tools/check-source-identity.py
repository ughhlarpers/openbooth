"""Check product text/filenames against a separately maintained identity policy.

Binary contents and historical source outside the supplied root are not scanned.
The policy is a development reference, never bundled with the application.
"""
import argparse
import hashlib
import json
import pathlib
import re

SHA256_RE = re.compile(r'^[0-9a-fA-F]{64}$')


def reject_nonstandard_constant(value):
    raise ValueError('nonstandard JSON constant ' + value)


def evidence_matches(relative, text, patterns):
    """Scan build evidence, skipping only validated digest-map values."""
    def unique_pairs(pairs):
        result = {}
        for key, value in pairs:
            if key in result:
                raise ValueError('duplicate key')
            result[key] = value
        return result

    try:
        data = json.loads(text, object_pairs_hook=unique_pairs,
                          parse_constant=reject_nonstandard_constant)
    except (ValueError, TypeError):
        return None
    rows = []

    def hit(value):
        return any(pattern.search(value) for pattern in patterns)

    def walk(value, field, depth, digest_map=False):
        if isinstance(value, dict):
            for key, child in value.items():
                key_field = f'{field}.{key}' if field else key
                if isinstance(key, str) and hit(key):
                    rows.append({'file': relative, 'field': key_field})
                if digest_map:
                    if isinstance(child, str) and SHA256_RE.fullmatch(child):
                        continue
                    walk(child, key_field, depth + 1, False)
                else:
                    walk(child, key_field, depth + 1, depth == 0 and key in ('sourceFiles', 'files'))
        elif isinstance(value, list):
            for index, item in enumerate(value):
                walk(item, f'{field}[{index}]', depth + 1, False)
        elif isinstance(value, str) and hit(value):
            rows.append({'file': relative, 'field': field or '<root>'})

    walk(data, '', 0, False)
    return rows


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--root', type=pathlib.Path, required=True)
    parser.add_argument('--label', action='append', default=[])
    parser.add_argument('--policy', type=pathlib.Path)
    parser.add_argument('--out', type=pathlib.Path, required=True)
    args = parser.parse_args()
    labels = list(args.label)
    policy_hash = None
    if args.policy:
        raw = args.policy.read_bytes()
        policy = json.loads(raw.decode('utf-8'))
        if not isinstance(policy, dict) or policy.get('version') != 1:
            parser.error('Unsupported source identity policy')
        excluded = policy.get('excludedLabels')
        if not isinstance(excluded, list) or not excluded:
            parser.error('Policy must contain a non-empty excludedLabels list')
        labels.extend(excluded)
        policy_hash = hashlib.sha256(raw).hexdigest()
    if not labels or any(not isinstance(label, str) or not label.strip() for label in labels):
        parser.error('Supply non-empty excluded labels through --policy or --label')
    if not args.root.is_dir():
        parser.error('Source root must be an existing directory')
    patterns = [re.compile(re.escape(label), re.I) for label in labels]
    extensions = {'.cpp', '.cc', '.c', '.h', '.hpp', '.py', '.cjs', '.mjs', '.js',
                  '.json', '.md', '.txt', '.cmake', '.rc', '.xml', '.svg', '.html',
                  '.css', '.plist', '.yml', '.yaml', '.sh', '.ps1'}
    rows = []
    count = 0
    for path in sorted(args.root.rglob('*')):
        if not path.is_file() or '__pycache__' in path.parts:
            continue
        relative = path.relative_to(args.root).as_posix()
        if any(pattern.search(relative) for pattern in patterns):
            rows.append({'file': relative, 'filenameMatch': True})
        if path.suffix.lower() not in extensions:
            continue
        text = path.read_text(encoding='utf-8', errors='strict')
        count += 1
        if path.name == 'build-evidence.json':
            evidence = evidence_matches(relative, text, patterns)
            if evidence is not None:
                rows.extend(evidence)
                continue
        lines = [i for i, line in enumerate(text.splitlines(), 1)
                 if any(pattern.search(line) for pattern in patterns)]
        if lines:
            rows.append({'file': relative, 'lines': lines})
    result = {'status': 'FAIL' if rows else 'PASS', 'filesChecked': count,
              'matches': rows,
              'scope': 'Native product text sources; validated SHA-256 values in build-evidence sourceFiles/files maps ignored; binary dependencies and preserved historical references excluded'}
    if policy_hash:
        result['policySHA256'] = policy_hash
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(result, indent=2), encoding='utf-8')
    print(json.dumps(result, indent=2))
    return int(bool(rows))


if __name__ == '__main__':
    raise SystemExit(main())
