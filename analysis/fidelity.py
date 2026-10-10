#!/usr/bin/env python3
"""Verify replay fidelity: DSP table memory vs rec frame payloads.
Usage: fidelity.py memdump.txt  (dump-mem output for e0e32,88 etc.)
Compares against decoded rec_routed frames.
"""
import re
import sys

MAGIC = 0xFEDCBA98
words = []
with open('/mnt/d/x32/emulator/run4/rec_routed.txt') as f:
    for ln in f:
        p = ln.split()
        if len(p) < 4 or int(p[1]) != 0:
            continue
        words.append(int(p[2], 16))
hits = [i for i in range(len(words)-5)
        if words[i] == MAGIC and words[i+1:i+6] == [0x0009800C, 2, 0, 0, 0]]
start = hits[-1]+6
frames = {}
i = start
while i < len(words):
    if words[i] != MAGIC or i+2 >= len(words):
        i += 1
        continue
    hdr, cnt = words[i+1], words[i+2]
    read = not (hdr & (1 << 30))
    j = i+3+(1 if read else 0)
    if not read:
        frames[hdr & 0xFFFFF] = words[j:j+cnt]
    i = j+cnt

mem = {}
cur = None
for ln in open(sys.argv[1]):
    m = re.match(r'\s*mem ([0-9a-f]+):', ln)
    if m:
        cur = int(m.group(1), 16)
        mem[cur] = []
        continue
    m = re.match(r'\s*[0-9a-f]+:([0-9a-f]{8})', ln)
    if m and cur is not None:
        mem[cur].append(int(m.group(1), 16))

for base, vals in sorted(mem.items()):
    pl = frames.get(base)
    if pl is None:
        print('%05x: no rec frame' % base)
        continue
    n = min(len(vals), len(pl))
    diffs = [(k, vals[k], pl[k]) for k in range(n) if vals[k] != pl[k]]
    print('%05x: mem=%d rec=%d diffs=%d %s' % (
        base, len(vals), len(pl), len(diffs),
        diffs[:8] if diffs else 'IDENTICAL'))
