#!/bin/sh
# Who reads the SP0 RX buffers (b8000-b83ff)? io: sport dma writes + cpu reads.
cd /mnt/d/x32/emulator
./build/x32emu dsp-replay run4/rec_fader.txt 0 --mark-ms 70000 \
  --settle-s 0.02 --window-s 0.002 --rx-only 0,A,0 \
  --wtrace b8000,b83ff,4000000 --wtrace-reads 2>&1 | grep -E '^RD' > /mnt/d/x32/analysis/rd_rxb.txt
awk '{split($3,p,"=");split($5,v,"=");n[p[2]]++; if(v[2]!="0")z[p[2]]++} END{for(k in n)print k,n[k],z[k]+0}' /mnt/d/x32/analysis/rd_rxb.txt | sort
