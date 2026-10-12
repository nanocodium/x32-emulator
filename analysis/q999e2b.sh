#!/bin/sh
echo "=== RD lines for 999e2 (sample) ==="
grep -E '^RD.*addr=999e2 ' /mnt/d/x32/analysis/wt_bus_999e0.txt | head -8
echo "=== RD pc counts for 999e2-999e9 ==="
grep -E '^RD.*addr=999e[2-9] ' /mnt/d/x32/analysis/wt_bus_999e0.txt | sed -E 's/.*pc=([0-9a-f]+).*/\1/' | sort | uniq -c | sort -rn
