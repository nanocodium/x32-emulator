#!/bin/sh
# Regression: CH1 fader control path + internal/strip PCM integrity.
# Replays run4/rec_fader.txt (CH1 fader 0dB -> -20.05dB) with a fixed
# settle/window so every number below is deterministic.
#
# EXPECTED_DB_W1W2_999E2 documents the CURRENT (blank-scene, unrouted)
# console state: the strip buffer 999e2 is pre-fader, so W1/W2 RMS is
# identical (0 dB). When output routing is established, the post-fader
# buffer must drop ~-20 dB instead: set EXPECTED_DB_W1W2_999E2=-20.05 then.
# Everything else asserted here (gains, tone presence, passthrough,
# boot, zero unsupported) must keep passing either way.
cd /mnt/d/x32/emulator || exit 1
EXPECTED_DB_W1W2_999E2="0.0"
TOL_DB="1.0"
OUT=$(./build/x32emu dsp-replay run4/rec_fader.txt 0 --mark-ms 70000 \
  --settle-s 0.5 --window-s 0.05 --rx-only 0,A,0 --freq 1000 \
  --peek e0ed3,c088e --peek-rms 999e2,c0e54 \
  2>&1)
echo "$OUT" | grep -E 'W[12]\]|verify reply|unsupported|SP4A' | head -20
python3 - "$OUT" "$EXPECTED_DB_W1W2_999E2" "$TOL_DB" <<'EOF'
import math, re, sys
out, exp_db, tol = sys.argv[1], float(sys.argv[2]), float(sys.argv[3])
def grab(pat):
    m = re.search(pat, out)
    assert m, 'missing: ' + pat
    return m
assert 'verify reply 0000073e' in out, 'boot verify reply'
m = grab(r'unsupported (\d+)')
assert m.group(1) == '0', 'unsupported instructions: ' + m.group(1)
g = {}
for tag in ('W1', 'W2'):
    for a in ('e0ed3', 'c088e'):
        m = grab(r'\[%s\] DSP DM\[%s\] = [0-9a-f]+ \(([0-9.e+-]+)\)' % (tag, a))
        g[(tag, a)] = float(m.group(1))
assert abs(g[('W1', 'c088e')] - 0.998875) < 1e-6, g
assert abs(g[('W2', 'c088e')] - 0.0994389) < 1e-6, g
assert abs(g[('W1', 'e0ed3')] - 0.99887) < 1e-4, g
assert abs(g[('W2', 'e0ed3')] - 0.0994389) < 1e-3, g
r = {}
for tag in ('W1', 'W2'):
    for a in ('999e2', 'c0e54'):
        m = grab(r'\[%s\] RMS\(%s\) = ([0-9.e+-]+)' % (tag, a))
        r[(tag, a)] = float(m.group(1))
assert r[('W1', '999e2')] > 0.2, r      # strip carries the tone (pre-gain)
assert r[('W1', 'c0e54')] > 0.05, r     # strip input live
db = 20*math.log10(r[('W2', '999e2')] / r[('W1', '999e2')])
assert abs(db - exp_db) < tol, '999e2 W1->W2 %+0.2f dB (expected %+.2f)' % (db, exp_db)
m = grab(r'SP4A slot2\s+W1\s+(-?[0-9.]+) dBFS\s+W2\s+(-?[0-9.]+) dBFS\s+delta\s+([+-]?[0-9.]+) dB')
assert abs(float(m.group(1)) + 21.07) < 0.6, m.groups()  # raw passthrough intact
assert abs(float(m.group(3))) < 0.05, m.groups()
print('dsp_fader_regress: PASS (999e2 W1->W2 %+.2f dB; expected %+.2f)' % (db, exp_db))
EOF
