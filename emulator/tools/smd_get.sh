#!/bin/sh
cd /mnt/d/x32/analysis || exit 1
curl -s -m 40 "https://smd.hu/Data/Analog/DSP/SHARC/" -o smd_index.html
echo "index size: $(wc -c < smd_index.html)"
grep -oE 'href="[^"]+"' smd_index.html | sed 's/href=//' | head -40
