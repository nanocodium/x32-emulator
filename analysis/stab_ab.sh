#!/bin/sh
# A/B/FADER states of rec_stab.txt.
cd /mnt/d/x32/emulator
for m in 63000 70000 79000; do
  ./build/x32emu dsp-replay run4/rec_stab.txt 0 --mark-ms $m \
    --settle-s 0.05 --window-s 0.02 --rx-only 0,A,0 --freq 1000 \
    --peek c088e,e0ed3,c090e --peek-rms 999e2,c0e54,c1044,c19c4,99252 \
    > /mnt/d/x32/analysis/stab_m$m.txt 2>&1
  echo "== mark $m"
  grep -E 'W[12]\]|DSP DM|SP4A slot2|SP5A|SP6A slot|SP7A' /mnt/d/x32/analysis/stab_m$m.txt | head -20
done
