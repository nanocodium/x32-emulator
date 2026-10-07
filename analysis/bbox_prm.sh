#!/bin/sh
cd /mnt/d/x32/analysis
pdftotext -bbox prm.pdf prm.xml
printf 'xml %s\n' "$(wc -c < prm.xml)"
