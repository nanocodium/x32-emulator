#!/bin/sh
# Readers of ST/mute words c0900-c0920 + values.
cd /mnt/d/x32/emulator
./build/x32emu dsp-replay run4/rec_sweep5.txt 0 --mark-ms 47536 \
  --settle-s 0.02 --window-s 0.002 --rx-only 0,A,0 \
  --wtrace c0900,c0920,2000000 --wtrace-reads 2>&1 | grep -E '^(WT|RD)' > /mnt/d/x32/analysis/wt_st.txt
f=/mnt/d/x32/analysis/wt_st.txt
wc -l $f
echo "== reads by pc (total/nonzero) =="
grep '^RD' $f | awk '{split($3,p,"=");split($5,v,"=");n[p[2]]++; if(v[2]!="0")z[p[2]]++} END{for(k in n)print k,n[k],z[k]+0}' | sort -k2 -n | tail -12
echo "== distinct addrs read =="
grep '^RD' $f | awk '{split($4,a,"=");split($5,v,"=");k[a[2]]++; if(v[2]!="0")z[a[2]]++} END{for(k in k)print k,k[k],z[k]+0}' | sort | head -40
