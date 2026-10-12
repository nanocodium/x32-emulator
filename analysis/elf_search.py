#!/usr/bin/env python3
"""Search dcpapp.elf for the RAM code sequence seen at 0x80140320."""
import struct

d = open('/mnt/d/x32/emulator/run4/dcpapp.elf', 'rb').read()
print('size %d (0x%x)' % (len(d), len(d)), flush=True)
seqs = {
    'halt14': [0xe3a00000, 0xee070f90, 0xe59e3000, 0xe3833401, 0xe58e3000,
               0xe59c3000, 0xe3833001, 0xe58c3000, 0xe10f0000, 0xe200003f,
               0xe121f000, 0xe10f0000, 0xe3800080, 0xe121f000],
    'ldr_orr_str': [0xe59e3000, 0xe3833401, 0xe58e3000],
}
for name, words in seqs.items():
    pat = struct.pack('<%dI' % len(words), *words)
    i = d.find(pat)
    print('%s: %s' % (name, ('file offset 0x%x (VA 0x%08x if base 0x80000000)' % (i, 0x80000000 + i)) if i >= 0 else 'no hit'), flush=True)
