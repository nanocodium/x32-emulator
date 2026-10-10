#!/usr/bin/env python3
"""Scene/show-related strings in dcpapp.bin + .init scene format check."""
import re

d = open(r'D:\x32\analysis\decrypted_413\binary\dcpapp.bin', 'rb').read()
strs = set(m.group(0) for m in re.finditer(rb'[ -~]{4,80}', d))
print('=== scene/show/load/save/recall/go/cue strings ===')
for s in sorted(strs):
    low = s.lower()
    if any(k in low for k in (b'scene', b'/show', b'snippet', b'recall',
                              b'scene load', b'load scene', b'go scene',
                              b'showfile', b'.scn', b'.shw')):
        print(' ', s)
        if sum(1 for _ in [0]):
            pass
