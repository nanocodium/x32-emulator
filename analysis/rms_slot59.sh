#!/bin/sh
# Does slot (3,B,3) feed the CH1 fader tap? Fill check + fader RMS.
cd /mnt/d/x32/emulator
./build/x32emu dsp-replay run4/rec_routed.txt 0 --mark-ms 70000 \
  --settle-s 0.05 --window-s 0.02 --rx-only 3,B,3 --freq 1000 \
  --peek e0ed3,c088e --peek-rms 999e2,999e4,c0e54,99252,99152 \
  --dump-mem 99252,8 \
  2>&1 | grep -E 'W[12]\]|DSP DM|mem 99252|^    9925'
