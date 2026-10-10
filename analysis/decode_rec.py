#!/usr/bin/env python3
"""Decode run4/rec_fader.txt (t_ns cs word reply) CS0 wire words into frames.
Usage: decode_rec.py [--cs 0] [--addr REGEX] [--summary]
Prints runtime frames after the last boot handshake.
"""
import re, sys, collections

path = '/mnt/d/x32/analysis/../emulator/run4/rec_fader.txt'
cs_want = 0
addr_re = None
summary = False
for a in sys.argv[1:]:
    if a.startswith('--cs'): cs_want = int(a.split('=')[1])
    elif a.startswith('--addr'): addr_re = re.compile(a.split('=')[1])
    elif a == '--summary': summary = True

MAGIC = 0xFEDCBA98
words = []   # (t_ns, word)
with open(path) as f:
    for ln in f:
        p = ln.split()
        if len(p) < 4: continue
        if int(p[1]) != cs_want: continue
        words.append((int(p[0]), int(p[2], 16)))
print('cs%d words: %d' % (cs_want, len(words)), file=sys.stderr)
w = [x[1] for x in words]
# find handshakes (magic,0009800C,2,0,0,0)
hits = [i for i in range(len(w)-5)
        if w[i]==MAGIC and w[i+1:i+6]==[0x0009800C,2,0,0,0]]
print('handshakes at word idx:', hits[-4:], file=sys.stderr)
start = hits[-1]+6 if hits else 0
t0 = words[start][0] if start < len(words) else 0
rt = words[start:]
frames = []
i = 0
rw = [x for _,x in rt]
while i < len(rw):
    if rw[i] != MAGIC or i+2 >= len(rw):
        i += 1; continue
    hdr, cnt = rw[i+1], rw[i+2]
    read = not (hdr & (1<<30))
    j = i+3+(1 if read else 0)
    payload = rw[j:j+cnt]
    frames.append((rt[i][0], hdr, cnt, read, payload))
    i = j+cnt
print('runtime frames: %d' % len(frames), file=sys.stderr)
if summary:
    seen = collections.OrderedDict()
    for t,hdr,cnt,read,pl in frames:
        seen.setdefault((hdr&0xFFFFF,read,cnt),[]).append((t,pl))
    print('distinct (addr,dir,count): %d' % len(seen))
    for (addr,read,cnt),pls in seen.items():
        t,pl = pls[-1]
        head = ' '.join('%08x'%x for x in pl[:4])
        print('  %s 0x%05x x%-4d n=%-5d last_t=%.1fs [%s%s]' % (
            'RD' if read else 'WR', addr, cnt, len(pls),
            (t-t0)/1e9, head, ' ...' if len(pl)>4 else ''))
else:
    for t,hdr,cnt,read,pl in frames:
        addr = hdr & 0xFFFFF
        if addr_re and not addr_re.search('%05x'%addr): continue
        print('t=%.3f %s 0x%05x x%d [%s]' % (
            (t-t0)/1e9, 'RD' if read else 'WR', addr, cnt,
            ' '.join('%08x'%x for x in pl[:8])))
