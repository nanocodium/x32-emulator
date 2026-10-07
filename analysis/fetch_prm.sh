#!/bin/sh
cd /mnt/d/x32/analysis
curl -sL -o prm.pdf 'https://docs.alexrp.com/21k/21k.pdf'
printf 'alexrp: %s bytes\n' "$(wc -c < prm.pdf)"
file prm.pdf 2>/dev/null || true
head -c 8 prm.pdf | od -c | head -1
