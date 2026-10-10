#!/bin/sh
# Three focused link traces (steady state, last ~5ms summarized).
cd /mnt/d/x32/emulator
mk() {
  ./build/x32emu dsp-replay run4/rec_routed.txt 0 --mark-ms 70000 \
    --settle-s 0.02 --window-s 0.002 --rx-only 0,A,0 \
    --wtrace $1,4000000 --wtrace-reads 2>&1 | grep -E '^(WT|RD)' > $2
}
mk 99d80,99de0 /mnt/d/x32/analysis/wt_99d.txt
mk c0e40,c0ec0 /mnt/d/x32/analysis/wt_c0e.txt
mk 999e0,99a00 /mnt/d/x32/analysis/wt_999e.txt
for f in /mnt/d/x32/analysis/wt_99d.txt /mnt/d/x32/analysis/wt_c0e.txt /mnt/d/x32/analysis/wt_999e.txt; do
  echo "== $f ($(wc -l < $f) lines)"
done
