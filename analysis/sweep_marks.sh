#!/bin/sh
# Replay rec_sweep at ABS marks inside routing states (handshake=24910ms).
# ST0: 27510-29810, ST1: 29810-32110, ON0(mute): 32110-34410, ON1: 34410+.
cd /mnt/d/x32/emulator
for m in 28410 30910 33210 36910; do
  ./build/x32emu dsp-replay run4/rec_sweep.txt 0 --mark-ms $m \
    --settle-s 0.05 --window-s 0.02 --rx-only 0,A,0 --freq 1000 \
    --peek e0ed3,c088e,c090e,c0910 --peek-rms 999e2,999e4,c0e54,99252,c19c4 \
    > /mnt/d/x32/analysis/sweep_m$m.txt 2>&1
  echo "== mark $m done"
  grep -E 'W[12]\]|DSP DM|SP4A slot2|SP5A|SP6A slot|SP7A' /mnt/d/x32/analysis/sweep_m$m.txt | head -24
done
