#!/bin/sh
cd /mnt/d/x32/emulator
RANGE=99ccc,99ccd,5000000 WIN=0.002 sh tools/wtrace.sh > /mnt/d/x32/analysis/wt_99ccc.txt
f=/mnt/d/x32/analysis/wt_99ccc.txt
sh /mnt/d/x32/analysis/wt_summary.sh $f
echo "== last 30 =="
tail -30 $f | cut -c1-160
grep -nE '^    0903(a[0-9a-f]|b[0-9a-f]|c[0-9a-f]|d[0-9a-f]|e[0-9a-f]):' /mnt/d/x32/analysis/mixdis.txt
