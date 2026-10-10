#!/bin/sh
# Writers/readers of a range: total / nonzero by pc.  usage: RANGE=lo,hi sh wt_bus.sh [extra args]
cd /mnt/d/x32/emulator
out=/mnt/d/x32/analysis/wt_bus_${RANGE%%,*}.txt
./build/x32emu dsp-replay run4/rec_fader.txt 0 --mark-ms 70000 \
  --settle-s 0.02 --window-s 0.002 ${RXARG:---rx-only 0,A,0} \
  --wtrace ${RANGE},3000000 --wtrace-reads "$@" 2>&1 | grep -E '^(WT|RD)' > $out
# only the last ~5 ms of DSP time (steady state)
last=$(tail -1 $out | sed -E 's/.*step=([0-9]+).*/\1/')
awk -v lo=$((last-1300000)) '{split($2,s,"="); if (s[2]+0 < lo) next;
  if ($1=="WT") { split($5,p,"="); split($10,v,"="); if ($6!=("issued=" substr($8,6))) next; k="W " p[2] }
  else { split($3,p,"="); split($5,v,"="); k="R " p[2] }
  n[k]++; if (v[2]!="0") z[k]++ } END { for (k in n) print k, n[k], z[k]+0 }' $out | sort
