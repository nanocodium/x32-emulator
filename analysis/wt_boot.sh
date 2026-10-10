#!/bin/sh
# Extent of the boot-time table init (pc 9005e) + runtime writers above e0eac.
cd /mnt/d/x32/emulator
./build/x32emu dsp-replay run4/rec_fader.txt 0 --mark-ms 70000 \
  --settle-s 0.02 --window-s 0.001 --rx-only 0,A,0 \
  --wtrace e0d80,e1000,400000 2>&1 | grep '^WT' > /mnt/d/x32/analysis/wt_boot.txt
f=/mnt/d/x32/analysis/wt_boot.txt
wc -l $f
echo "== boot pc=9005e issued range =="
grep 'pc=9005e' $f | grep -v '(alias)' | awk '{split($6,a,"="); print a[2]}' | sort -u | awk 'NR==1{first=$1} {last=$1; n++} END{print n, first, last}'
echo "== runtime (non-alias) writers to e0ead..e0ed0 =="
grep -v '(alias)' $f | awk '$8>="addr=e0ead" && $8<="addr=e0ed0" {print $5}' | sort | uniq -c
echo "== runtime writers to e0ed1..e0f40 (non-alias) =="
grep -v '(alias)' $f | awk '$8>="addr=e0ed1" {print $5}' | sort | uniq -c | sort -rn | head
