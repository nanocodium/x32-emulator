#!/usr/bin/env python3
"""Find OSC format fragments and param names in dcpapp.elf."""
import re

d = open('/mnt/d/x32/emulator/run4/dcpapp.elf', 'rb').read()
strs = set(m.group(0) for m in re.finditer(rb'[ -~]{3,64}', d))
print('=== fmt-ish with ch/02:')
for s in sorted(strs):
    if b'ch/' in s and b'%' in s:
        print(' ', s)
print('=== lone param-ish words:')
want = [b'fader', b'mute', b'stereo', b'mono', b'assign', b'routing',
        b'source', b'/ch/', b'/bus/', b'/main/', b'/mtx/', b'/aux',
        b'swit', b'%02d', b'%s/mix', b'mix/%s']
seen = set()
for s in sorted(strs):
    for w in want:
        if w in s and s not in seen:
            seen.add(s)
            print(' ', s)
            break
print('=== config/routing context:')
i = d.find(b'config/routing')
print(d[max(0, i-120):i+120])
