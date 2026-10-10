#!/bin/sh
f=/mnt/d/x32/analysis/rw_ccc.txt
n=$(grep -n 'addr=99ccc old=[0-9a-f]* new=[1-9a-f]' $f | tail -1 | cut -d: -f1)
echo "line $n"
sed -n "$((n-20)),$((n+30))p" $f | grep -E 'addr=99ccc|addr=99cce' | cut -c1-150
