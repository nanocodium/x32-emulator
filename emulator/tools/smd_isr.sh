#!/bin/sh
cd /mnt/d/x32/analysis || exit 1
base="https://smd.hu/Data/Analog/DSP/SHARC/ADSP-21160%20Instruction%20Set%20Reference"
curl -s -m 40 "$base/" -o isr_index.html
echo "isr index size: $(wc -c < isr_index.html)"
grep -oE 'href="[^"]+"' isr_index.html | sed 's/href=//'
