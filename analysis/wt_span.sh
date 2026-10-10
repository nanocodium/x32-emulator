#!/bin/sh
for f in /mnt/d/x32/analysis/wt_bus_c19c0.txt /mnt/d/x32/analysis/wt_bus_c1800.txt /mnt/d/x32/analysis/wt_tx.txt; do
  echo "== $f"
  head -1 "$f" | cut -c1-70
  tail -1 "$f" | cut -c1-70
  grep -c '^WT' "$f"
done
echo "== issued writes to c19c4-c1a13 anywhere in c19c0 log:"
grep -E 'issued=c19c[4-9a-f] |issued=c19d|issued=c19e|issued=c19f|issued=c1a0|issued=c1a1[0-3] ' /mnt/d/x32/analysis/wt_bus_c19c0.txt | head -5
echo "(end)"
