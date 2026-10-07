#!/bin/sh
cd /mnt/d/x32/analysis || exit 1
base="https://smd.hu/Data/Analog/DSP/SHARC/ADSP-21160%20Instruction%20Set%20Reference"
for f in summary instintr inst_cmp; do
    curl -s -m 120 -o "$f.pdf" "$base/$f.pdf"
    pdftotext -layout "$f.pdf" "$f.txt" 2>/dev/null
    echo "$f: $(wc -c < $f.pdf) bytes pdf, $(wc -l < $f.txt 2>/dev/null) lines txt"
done
