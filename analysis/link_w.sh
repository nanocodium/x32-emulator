#!/bin/sh
# writers (issued) to addr regex in wt file + value distribution
f=$1; re=$2
last=$(tail -1 $f | sed -E 's/.*step=([0-9]+).*/\1/')
grep '^WT' "$f" | awk -v lo=$((last-1300000)) -v re="$re" '{split($2,s,"="); if (s[2]+0<lo) next;
  split($6,aa,"="); if (aa[2] !~ re) next; if ($6!=("issued=" substr($8,6))) next;
  split($5,pp,"="); split($10,vv,"="); npc["W "pp[2]]++; cv[aa[2]" "vv[2]]++}
  END{print "-- by pc:"; for (q in npc) print " ",npc[q],q; print "-- values:"; for (q in cv) print " ",cv[q],q}' | head -40
