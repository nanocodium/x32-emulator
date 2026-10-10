#!/bin/sh
# Writers/readers/values for the fader-tap state range 99240-99280.
cd /mnt/d/x32/emulator
./build/x32emu dsp-replay run4/rec_routed.txt 0 --mark-ms 70000 \
  --settle-s 0.02 --window-s 0.002 --rx-only 0,A,0 \
  --wtrace 99240,99280,4000000 --wtrace-reads 2>&1 | grep -E '^(WT|RD)' > /mnt/d/x32/analysis/wt_states.txt
wc -l /mnt/d/x32/analysis/wt_states.txt
