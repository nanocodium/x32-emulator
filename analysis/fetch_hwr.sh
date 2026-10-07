#!/bin/sh
cd /mnt/d/x32/analysis
curl -sL -o hwr2137x.pdf 'https://archive.org/download/manuallib-id-2700723/2700723.pdf'
printf 'size %s\n' "$(wc -c < hwr2137x.pdf)"
md5sum hwr2137x.pdf
pdftotext -layout hwr2137x.pdf hwr2137x.txt && printf 'txt %s\n' "$(wc -c < hwr2137x.txt)"
