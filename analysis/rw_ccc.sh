#!/bin/sh
# Interleaved reads+writes of 99ccc..99cdb near the end of the run.
cd /mnt/d/x32/emulator
./build/x32emu dsp-replay run4/rec_fader.txt 0 --mark-ms 70000 \
  --settle-s 0.02 --window-s 0.002 --rx-only 0,A,0 \
  --wtrace 99ccc,99cdb,4000000 --wtrace-reads 2>&1 |
  grep -E '^(WT|RD)' > /mnt/d/x32/analysis/rw_ccc.txt
f=/mnt/d/x32/analysis/rw_ccc.txt
wc -l $f
echo "== reads by pc: total / nonzero =="
awk '/^RD/{split($3,p,"=");split($5,v,"=");n[p[2]]++; if(v[2]!="0")z[p[2]]++}
     END{for(k in n)print k,n[k],z[k]+0}' $f
echo "== tail (one block) =="
grep -vE 'addr=99cc[d-f]|addr=99cd[13579bdf]' $f | tail -60 | cut -c1-150
