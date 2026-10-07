#!/bin/sh
cd /mnt/d/x32/analysis
for f in instgrp1 instgrp2 instgrp3 instgrp4; do
    echo "===== $f ====="
    head -c 1200 "$f.txt"
    echo
done
