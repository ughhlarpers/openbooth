"""Check the pinned, unmodified native peer runtime before bundling it."""
import hashlib
import json
from pathlib import Path

root = Path(__file__).resolve().parents[1] / 'Network/vendor/rtc'
lock = json.loads((root / 'dependency-lock.json').read_text(encoding='utf-8'))
actual = {p.relative_to(root / 'node_modules').as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
          for p in (root / 'node_modules').rglob('*') if p.is_file()}
if lock.get('version') != 1 or lock.get('platform') != 'win32-x64' or actual != lock.get('files'):
    raise SystemExit('Native peer dependency differs from its pinned runtime')
print(json.dumps({'status': 'PASS', 'runtimeFiles': len(actual), 'platform': lock['platform']}))
