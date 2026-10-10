#!/bin/sh
# summarize a link wt file: span, per-pc R/W counts (nonzero), value dist for addrs
f=$1; addrs=$2
echo "== $f"
head -1 "$f" | cut -c1-60
tail -1 "$f" | cut -c1-60
last=$(tail -1 "$f" | sed -E 's/.*step=([0-9]+).*/\1/')
grep -E '^(WT|RD)' "$f" | awk -v lo=$((last-1300000)) '{split($2,s,"="); if (s[2]+0 < lo) next;
  if ($1=="WT") { split($5,p,"="); split($10,v,"="); split($8,a,"="); if ($6!=("issued=" a[2])) next; k="W "p[2]" "a[2] }
  else { split($3,p,"="); split($5,v,"="); split($4,a,"="); k="R "p[2]" "a[2] }
  n[k]++; if (v[2]!="0" && v[2]!="80000000") z[k]++ } END { for (k in n) print k, n[k], z[k]+0 }' | sort | head -50
