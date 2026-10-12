#!/bin/sh
grep -E 'addr=999e[24] ' /mnt/d/x32/analysis/wt_bus_999e0.txt | cut -c1-120 | awk '{print $1, $5}' | sort | uniq -c | sort -rn | head -20
echo "=== 999e2 values (nonzero) ==="
grep -E 'issued=999e2 ' /mnt/d/x32/analysis/wt_bus_999e0.txt | grep -v 'new=0$' | head -5 | cut -c1-160
