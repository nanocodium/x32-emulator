#!/bin/sh
# W1 vs W2 RMS of internal buffers across the fader move.
cd /mnt/d/x32/emulator
./build/x32emu dsp-replay run4/rec_routed.txt 0 --mark-ms 70000 \
  --settle-s 0.05 --window-s 0.02 --rx-only ${RXARG:-0,A,0} --freq 1000 \
  --peek e0ed3,c088e --peek-rms 999e2,999e4,c0e54,99252,b8582 \
  2>&1 | grep -E 'W[12]\]|DSP DM|cs0:|mark frame'
