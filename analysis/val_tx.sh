#!/bin/sh
# value distribution of issued TX writes by buffer (last 5ms of wt_tx log)
f=/mnt/d/x32/analysis/wt_tx.txt
last=$(tail -1 $f | sed -E 's/.*step=([0-9]+).*/\1/')
grep '^WT' $f | awk -v lo=$((last-1300000)) '{split($2,s,"="); if (s[2]+0<lo) next;
  if ($6!=("issued=" substr($8,6))) next;
  split($6,a,"="); split($10,v,"="); ad=strtonum("0x" a[2]);
  if (ad>=0xb8580) b="SP4"; else if (ad>=0xb8500) b="SP5";
  else if (ad>=0xb8480) b="SP6A"; else if (ad>=0xb8440) b="SP7B"; else b="SP7A";
  c[b" "v[2]]++} END{for(k in c) print c[k],k}' | sort -rn | head -25
