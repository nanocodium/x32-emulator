#!/bin/sh
cd /mnt/d/x32/analysis
for f in instgrp1 instgrp2 instgrp3 instgrp4; do
    pdftotext -layout "$f.pdf" "$f.txt"
    printf '%s %s\n' "$f" "$(wc -c < "$f.txt")"
done
