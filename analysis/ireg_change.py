import sys, re
# Print trace lines where a given I register changes. usage: ireg_change.py trace.txt 7
f, k = sys.argv[1], int(sys.argv[2])
prev = None
prevline = ''
for ln in open(f):
    m = re.search(r'I0-7: (.*?) I8-15: (.*?)( R:|$)', ln)
    if not m: continue
    regs = m.group(1).split() + m.group(2).split()
    v = regs[k]
    if v != prev:
        print('PREV:', prevline[:110].rstrip())
        print('NOW : ', ln[:110].rstrip(), f'I{k}={v}')
        prev = v
    prevline = ln
