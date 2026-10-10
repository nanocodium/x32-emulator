#!/bin/sh
# Readers of the c0080 flag block (first 16 words) + values.
cd /mnt/d/x32/emulator
./build/x32emu dsp-replay run4/rec_routed.txt 0 --mark-ms 70000 \
  --settle-s 0.02 --window-s 0.002 --rx-only 0,A,0 \
  --wtrace c0080,c0090,2000000 --wtrace-reads 2>&1 | grep -E '^(WT|RD)' > /mnt/d/x32/analysis/wt_flags.txt
f=/mnt/d/x32/analysis/wt_flags.txt
wc -l $f
echo "== reads by pc =="
grep '^RD' $f | awk '{split($3,p,"=");split($5,v,"=");n[p[2]]++; if(v[2]!="0")z[p[2]]++} END{for(k in n)print k,n[k],z[k]+0}' | sort -k2 -n | tail -15
echo "== writes by pc =="
grep '^WT' $f | grep -v '(alias)' | awk '{split($5,p,"=");n[p[2]]++} END{for(k in n)print k,n[k]}' | sort -k2 -n | tail -8
