#!/bin/sh
# Wide W1/W2 RMS net over candidate post-fader buffers + buses + TX.
cd /mnt/d/x32/emulator
./build/x32emu dsp-replay run4/rec_routed.txt 0 --mark-ms 70000 \
  --settle-s 0.5 --window-s 0.05 --rx-only ${RXARG:-0,A,0} --freq 1000 \
  --peek e0ed3,c088e \
  --peek-rms 999e0,999e2,999e4,999e6,999e8,999ea,999ec,999ee,99ccc,99cce,c19c4,c1a14,c1a24,99252 \
  2>&1 | grep -E 'W[12]\]|DSP DM'
