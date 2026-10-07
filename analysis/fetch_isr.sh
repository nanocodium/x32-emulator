#!/bin/sh
cd /mnt/d/x32/analysis
base='http://smd.hu/Data/Analog/DSP/SHARC/ADSP-21160%20Instruction%20Set%20Reference/'
for f in instgrp1 instgrp2 instgrp3 instgrp4 is_conts is_index; do
    curl -sL -o "$f.pdf" "$base$f.pdf"
    printf '%s %s\n' "$f" "$(wc -c < "$f.pdf")"
done
