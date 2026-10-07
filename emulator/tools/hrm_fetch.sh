#!/bin/sh
set -e
cd /tmp
curl -sL "https://archive.org/metadata/manualzilla-id-5863660" -o meta.json
python3 - <<'PY'
import json
m = json.load(open('/tmp/meta.json'))
print('item:', m.get('metadata', {}).get('identifier'))
for f in m.get('files', []):
    if f.get('name', '').lower().endswith('.pdf'):
        print('PDF:', f['name'], f.get('size'))
PY
