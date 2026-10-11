#!/bin/sh
# A/B across e0b45 table changes: W1 = init tables, W2 = sends-applied tables.
cd /mnt/d/x32/emulator
./build/x32emu dsp-replay run4/rec_sweep6.txt 0 --mark-ms 28087 \
  --settle-s 0.05 --window-s 0.02 --rx-only 0,A,0 --freq 1000 \
  --peek c088e,e0ed3 --peek-rms 999e2,c0e54,c0e84,c1044,c1a24,c19c4,99252 \
  > /mnt/d/x32/analysis/e0b45_ab.txt 2>&1
grep -E 'W[12]\]|DSP DM|SP4A slot2|SP5A|SP6A slot|SP7A|cs0:|mark frame' /mnt/d/x32/analysis/e0b45_ab.txt | head -30
