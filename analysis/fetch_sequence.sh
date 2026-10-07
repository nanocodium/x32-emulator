#!/bin/sh
cd /mnt/d/x32/analysis
base='http://smd.hu/Data/Analog/DSP/SHARC/ADSP-21160%20Hardware%20Reference/'
curl -sL -o sequence.pdf "$base"sequence.pdf
printf 'downloaded %s\n' "$(wc -c < sequence.pdf)"
pdftotext -layout sequence.pdf sequence.txt
printf 'text %s\n' "$(wc -c < sequence.txt)"
