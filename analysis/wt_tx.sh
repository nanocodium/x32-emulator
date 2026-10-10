#!/bin/sh
# Writers to ALL TX ping buffers (SP5A b8500, SP5B b8540, SP4A b8580, SP4B b85c0,
# SP6A b8480, SP6B b84c0, SP7A b8400, SP7B b8440) in steady state.
cd /mnt/d/x32/emulator
./build/x32emu dsp-replay run4/rec_fader.txt 0 --mark-ms 70000 \
  --settle-s 0.02 --window-s 0.002 --rx-only 0,A,0 \
  --wtrace b8400,b87ff,2000000 --wtrace-reads 2>&1 | grep -E '^(WT|RD)' > /mnt/d/x32/analysis/wt_tx.txt
f=/mnt/d/x32/analysis/wt_tx.txt
wc -l $f
last=$(tail -1 $f | sed -E 's/.*step=([0-9]+).*/\1/')
awk -v lo=$((last-1300000)) '{split($2,s,"="); if (s[2]+0 < lo) next;
  if ($1=="WT") { split($5,p,"="); split($10,v,"="); split($8,a,"="); if ($6!=("issued=" a[2])) next;
    buf=(strtonum("0x" a[2])>=0xb8580)?"SP4":((strtonum("0x" a[2])>=0xb8500)?"SP5":((strtonum("0x" a[2])>=0xb8480)?"SP6":"SP7"));
    k="W "buf" "p[2] } else { split($3,p,"="); split($5,v,"="); k="R "p[2] }
  n[k]++; if (v[2]!="0") z[k]++ } END { for (k in n) print k, n[k], z[k]+0 }' $f | sort
