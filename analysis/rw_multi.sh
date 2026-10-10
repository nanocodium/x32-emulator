#!/bin/sh
# Same read/write trace of 99ccc..99cef but with a tone on every RX slot.
cd /mnt/d/x32/emulator
./build/x32emu dsp-replay run4/rec_fader.txt 0 --mark-ms 70000 \
  --settle-s 0.02 --window-s 0.002 --multitone \
  --wtrace 99ccc,99cef,4000000 --wtrace-reads 2>&1 |
  grep -E '^(WT|RD)' > /mnt/d/x32/analysis/rw_multi.txt
f=/mnt/d/x32/analysis/rw_multi.txt
wc -l $f
echo "== reads by pc: total / nonzero (top) =="
awk '/^RD/{split($3,p,"=");split($5,v,"=");n[p[2]]++; if(v[2]!="0")z[p[2]]++}
     END{for(k in n)print k,n[k],z[k]+0}' $f | sort -k3 -n -r | head -12
echo "== writes by pc: total / nonzero =="
awk '/^WT/{split($5,p,"=");split($10,v,"=");n[p[2]]++; if(v[2]!="0")z[p[2]]++}
     END{for(k in n)print k,n[k],z[k]+0}' $f
