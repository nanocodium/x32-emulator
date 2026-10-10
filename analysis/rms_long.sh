#!/bin/sh
# Long-settle fader test under multitone (all slots live -> tap states live).
cd /mnt/d/x32/emulator
./build/x32emu dsp-replay run4/rec_routed.txt 0 --mark-ms 70000 \
  --settle-s 0.5 --window-s 0.05 --multitone \
  --peek e0ed3,c088e --peek-rms 999e2,999e4,c0e54,99252,99152 \
  2>&1 | grep -E 'W[12]\]|DSP DM'
