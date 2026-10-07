#!/bin/sh
cd /tmp || exit 1
base="https://smd.hu/Data/Analog/DSP/SHARC/Linker%20%26%20Utilities%20Manual"
for f in formats contents utility; do
    curl -sL -o "$f.pdf" "$base/$f.pdf"
    pdftotext -layout "$f.pdf" "$f.txt" 2>/dev/null
done
ls -la *.pdf *.txt 2>/dev/null
echo "=== grep data block header ==="
grep -n -i "data block header\|byte count\|block header" formats.txt contents.txt utility.txt 2>/dev/null | head -30
