#!/bin/sh
# per (kind,pc) list of distinct addresses touched in last ~5ms, with nonzero counts
f=$1; pcre=$2
last=$(tail -1 $f | sed -E 's/.*step=([0-9]+).*/\1/')
awk -v lo=$((last-1300000)) -v re="$pcre" '{split($2,s,"="); if (s[2]+0 < lo) next;
  if ($1=="WT") { split($5,p,"="); split($10,v,"="); split($8,a,"="); if ($6!=("issued=" a[2])) next; k="W"}
  else { split($3,p,"="); split($5,v,"="); split($4,a,"="); k="R" }
  if (p[2] !~ re) next;
  key=k" "p[2]" "a[2]; n[key]++; if (v[2]!="0") z[key]++ }
  END { for (k in n) print k, n[k], z[k]+0 }' $f | sort -k2,2 -k3,3
