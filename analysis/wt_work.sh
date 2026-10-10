#!/bin/sh
# Readers of working-ST region e0f40-e0f70 + values.
cd /mnt/d/x32/emulator
./build/x32emu dsp-replay run4/rec_sweep5.txt 0 --mark-ms 47536 \
  --settle-s 0.02 --window-s 0.002 --rx-only 0,A,0 \
  --wtrace e0f40,e0f70,2000000 --wtrace-reads 2>&1 | grep -E '^(WT|RD)' > /mnt/d/x32/analysis/wt_work.txt
f=/mnt/d/x32/analysis/wt_work.txt
wc -l $f
echo "== reads by pc =="
grep '^RD' $f | awk '{split($3,p,"=");split($5,v,"=");n[p[2]]++; if(v[2]!="0")z[p[2]]++} END{for(k in n)print k,n[k],z[k]+0}' | sort -k2 -n | tail -12
