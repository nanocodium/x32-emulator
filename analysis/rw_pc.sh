#!/bin/sh
# usage: rw_pc.sh file pcregex   -> reads by pc matching: total / nonzero
awk -v re="$2" '/^RD/{split($3,p,"=");split($5,v,"=");
  if (p[2] ~ re) { n[p[2]]++; if (v[2]!="0") z[p[2]]++ } }
  END{for(k in n)print k,n[k],z[k]+0}' "$1"
