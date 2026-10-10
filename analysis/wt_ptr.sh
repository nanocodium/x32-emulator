#!/bin/sh
# Who writes the pointer table read via DM(I6) (I6 ~ e0d9x..e0e2x)?
cd /mnt/d/x32/emulator
./build/x32emu dsp-replay run4/rec_fader.txt 0 --mark-ms 70000 \
  --settle-s 0.02 --window-s 0.001 --rx-only 0,A,0 \
  --wtrace e0d80,e0e40,400000 2>&1 | grep '^WT' > /mnt/d/x32/analysis/wt_ptr.txt
f=/mnt/d/x32/analysis/wt_ptr.txt
wc -l $f
echo "== writes by src/pc: total =="
awk '{print $4,$5}' $f | sort | uniq -c | sort -rn | head
echo "== final value per addr (issued writes) =="
awk '$6==("issued=" substr($8,6)) {v[$8]=$10} END{for(a in v)print a,v[a]}' $f | sort | head -200
