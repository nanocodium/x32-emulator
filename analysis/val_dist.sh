#!/bin/sh
# value distribution of issued writes by pc regex in a wt file (last 5ms)
f=$1; re=$2
last=$(tail -1 $f | sed -E 's/.*step=([0-9]+).*/\1/')
grep '^WT' $f | awk -v lo=$((last-1300000)) -v re="$re" '{split($2,s,"="); if (s[2]+0<lo) next;
  split($5,p,"="); if (p[2] !~ re) next; if ($6!=("issued=" substr($8,6))) next;
  split($10,v,"="); n[v[2]]++} END{for(k in n) print n[k],k}' | sort -rn | head -12
