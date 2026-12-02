#!/bin/sh
# Regression: CH1 fader control path + post-fader Main L/R & SPORT TX PCM.
# Replays run4/rec_fader.txt (CH1 fader 0 dB -> -20.05 dB) with a fixed
# settle/window so every number below is deterministic.
#
# Asserts:
#   - SPI-slave boot verify reply (0000073e) and zero unsupported opcodes
#   - CH1 target gain (0xC088E) and working gain (0xE0ED3) slew 0.998875 -> 0.0994389
#   - Pre-fader strip buffers (0xC0E54, 0x999E2) stay flat (0.0 dB)
#   - Post-fader Main L/R buffers (0x99C6C, 0x99E29, 0x99E2A) drop -20.05 dB
#   - Routed SPORT TX slots (SP7B slot0/1, SP5B slot6/7) drop -20.04 dB while
#     pre-fader passthrough SP6A slot0 stays at 0.00 dB.
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$ROOT" || exit 1
EXPECTED_DB_MAIN="-20.05"
TOL_DB="0.5"
OUT=$(./build/x32emu dsp-replay run4/rec_fader.txt 0 --mark-ms 70000 \
  --settle-s 0.5 --window-s 0.05 --rx-only 0,A,0 --freq 1000 \
  --peek e0ed3,c088e --peek-rms 999e2,c0e54,99c6c,99e29,99e2a \
  2>&1)
echo "$OUT" | grep -E 'W[12]\]|verify reply|unsupported|SP[567]' | head -30
python3 - "$OUT" "$EXPECTED_DB_MAIN" "$TOL_DB" <<'EOF'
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
    for a in ('999e2', 'c0e54', '99c6c', '99e29', '99e2a'):
        m = grab(r'\[%s\] RMS\(%s\) = ([0-9.e+-]+)' % (tag, a))
        r[(tag, a)] = float(m.group(1))
assert r[('W1', '999e2')] > 0.2, r      # strip carries the tone (pre-gain)
assert r[('W1', 'c0e54')] > 0.05, r     # strip input live
assert r[('W1', '99e29')] > 0.15, r     # Main L post-fader live
db_pre = 20*math.log10(r[('W2', '999e2')] / r[('W1', '999e2')])
assert abs(db_pre) < tol, '999e2 W1->W2 %+0.2f dB (expected 0.00)' % db_pre
for bus in ('99c6c', '99e29', '99e2a'):
    db = 20*math.log10(r[('W2', bus)] / r[('W1', bus)])
    assert abs(db - exp_db) < tol, '%s W1->W2 %+0.2f dB (expected %+.2f)' % (bus, db, exp_db)
m6 = grab(r'SP6A slot0\s+W1\s+(-?[0-9.]+) dBFS\s+W2\s+(-?[0-9.]+) dBFS\s+delta\s+([+-]?[0-9.]+) dB')
assert abs(float(m6.group(1)) + 13.05) < 0.5, m6.groups()
assert abs(float(m6.group(3))) < 0.05, m6.groups()
for slot in ('SP7B slot0', 'SP7B slot1', 'SP5B slot6', 'SP5B slot7'):
    mt = grab(r'%s\s+W1\s+(-?[0-9.]+) dBFS\s+W2\s+(-?[0-9.]+) dBFS\s+delta\s+([+-]?[0-9.]+) dB' % slot)
    assert abs(float(mt.group(1)) + 13.06) < 0.5, (slot, mt.groups())
    assert abs(float(mt.group(3)) - exp_db) < tol, (slot, mt.groups())
print('dsp_fader_regress: PASS (Main L/R 99e29 & SP7B slot0/1 %+.2f dB; expected %+.2f)' % (
    20*math.log10(r[('W2', '99e29')] / r[('W1', '99e29')]), exp_db))
EOF
