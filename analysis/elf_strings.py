#!/usr/bin/env python3
"""Search dcpapp.elf for OSC routing nodes and DSP table constants."""
import re, struct, sys

d = open('/mnt/d/x32/emulator/run4/dcpapp.elf', 'rb').read()
print('size', len(d))

for pat in [rb'/ch/01/mix/st', rb'mix/st', rb'/main/st/mix/on',
            rb'grp/dca', rb'config/routing', rb'/outputs/']:
    hits = [m.start() for m in re.finditer(re.escape(pat), d)]
    print(pat, '->', ['0x%x' % h for h in hits[:5]], '(%d)' % len(hits))

for name, val in [('99ccc', 0x99ccc), ('99cdb', 0x99cdb), ('99cdc', 0x99cdc),
                  ('99152', 0x99152), ('e0e32', 0xe0e32), ('c088e', 0xc088e)]:
    b = struct.pack('<I', val)
    hits = [m.start() for m in re.finditer(re.escape(b), d)]
    print('const %s -> %d hits' % (name, len(hits)), ['0x%x' % h for h in hits[:8]])
