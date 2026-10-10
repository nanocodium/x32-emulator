#!/bin/sh
# A/B: W1 = bus ST OFF (defaults), W2 = bus ST 1-4 ON (phase_b flips).
cd /mnt/d/x32/emulator
./build/x32emu dsp-replay run4/rec_sweep4.txt 0 --mark-ms 25601 \
  --settle-s 0.05 --window-s 0.02 --rx-only 0,A,0 --freq 1000 \
  --peek c088e,e0ed3 --peek-rms 999e2,c0e54,c1044,c1a24,c19c4 \
  > /mnt/d/x32/analysis/busst_ab.txt 2>&1
grep -E 'W[12]\]|DSP DM|SP4A slot2|SP5A|SP6A slot|SP7A|mark frame' /mnt/d/x32/analysis/busst_ab.txt | head -28
