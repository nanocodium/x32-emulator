#!/bin/sh
# distinct new= values per issued address (last 5ms of wt file)
f=$1
last=$(tail -1 $f | sed -E 's/.*step=([0-9]+).*/\1/')
grep '^WT' $f | awk -v lo=$((last-1300000)) '{split($2,s,"="); if (s[2]+0<lo) next;
  if ($6!=("issued=" substr($8,6))) next;
  split($6,a,"="); split($10,v,"="); c[a[2]" "v[2]]++}
  END{for(k in c) print c[k],k}' | sort -k2 | head -40
