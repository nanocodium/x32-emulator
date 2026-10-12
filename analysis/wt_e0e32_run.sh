#!/bin/sh
# Runtime writers of e0d80..e0e40 (I8/I14 + e0e32) across sweep3 source flips.
cd /mnt/d/x32/emulator || exit 1
./build/x32emu dsp-replay run4/rec_sweep3.txt 0 --mark-ms 27000 \
  --settle-s 0.02 --window-s 0.002 --rx-only 0,A,0 \
  --wtrace e0d80,e0e40,4000000 2>&1 | grep -E '^(cs0|  mark frame|WT)' > /mnt/d/x32/analysis/wt_e0e32_run.txt
echo "exit=$? lines=$(wc -l < /mnt/d/x32/analysis/wt_e0e32_run.txt)"
