#!/bin/sh
cd /mnt/d/x32/analysis
base='http://smd.hu/Data/Analog/DSP/SHARC/ADSP-21160%20Hardware%20Reference/'
curl -sL -o dataaddr.pdf "$base"dataaddr.pdf
printf 'pdf %s\n' "$(wc -c < dataaddr.pdf)"
pdftotext -layout dataaddr.pdf dataaddr.txt
printf 'txt %s\n' "$(wc -c < dataaddr.txt)"
