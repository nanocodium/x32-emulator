"""Analyze a captured TX tap: full time series incl. zeros."""
import struct, sys, math

path = sys.argv[1]
raw = open(path, 'rb').read()
n = len(raw) // 4
x = struct.unpack('<%di' % n, raw[:n*4])
print('samples:', n)
nz = [(i, v) for i, v in enumerate(x) if v]
print('nonzero:', len(nz))
if nz:
    print('first nz at sample:', nz[0][0], 'last nz at sample:', nz[-1][0])
    peak = max(abs(v) for _, v in nz)
    print('peak int: %d (%.4f FS)' % (peak, peak / 2147483647.0))
    print('gain vs 0.25FS in: %.4f dB' % (20*math.log10((peak/2147483647.0)/0.25)))
    print('mean(all): %.2f' % (sum(x)/n))
    vals = [v for _, v in nz[:2000]]
    print('nUnique(first 2000 nz):', len(set(vals)))
    # periodicity of nz run: show values around first nz
    i0 = nz[0][0]
    print('window@first-nz:', list(x[i0:i0+16]))
    # sine check on longest nz run: correlate with 1kHz
    best = None
    for f in (100, 250, 1000, 4000):
        s = sum(v*math.sin(2*math.pi*f*i/48000.0) for i, v in nz[:2000])
        c = sum(v*math.cos(2*math.pi*f*i/48000.0) for i, v in nz[:2000])
        mag = math.hypot(s, c) / min(len(nz), 2000)
        if best is None or mag > best[1]: best = (f, mag)
    print('best sine match: %d Hz (corr %.1f vs peak %d)' % (best[0], best[1], peak))
