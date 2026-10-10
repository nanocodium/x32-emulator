#!/usr/bin/env python3
"""List OSC-ish strings in dcpapp.elf to learn the real node tree."""
import re

d = open('/mnt/d/x32/emulator/run4/dcpapp.elf', 'rb').read()
strs = set()
for m in re.finditer(rb'[ -~]{4,80}', d):
    s = m.group(0)
    if b'/' in s:
        strs.add(s)
mix = sorted(s for s in strs if b'mix' in s.lower())
print('=== strings containing mix (%d):' % len(mix))
for s in mix[:80]:
    print(' ', s)
print('=== strings containing "st" as node-ish:')
for s in sorted(strs):
    if re.search(rb'/(st|on|mono|ST)(/|$|\x00)', s):
        print(' ', s)
        if sum(1 for _ in [0]) and len([s]) > 60:
            break
