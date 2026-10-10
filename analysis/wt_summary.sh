#!/bin/sh
f=${1:-/mnt/d/x32/analysis/wt_99cxx.txt}
echo "== lines: $(wc -l < "$f")"
echo "== by src/pc/view/addr : total, nonzero =="
awk '{k=$4" "$5" "$7" "$8; n[k]++; if ($10!="new=0") z[k]++}
     END{for(k in n) print n[k], z[k]+0, k}' "$f" | sort -k3 | head -60
echo "== first nonzero writes =="
awk '$10!="new=0"' "$f" | head -10
echo "== last lines =="
tail -4 "$f"
