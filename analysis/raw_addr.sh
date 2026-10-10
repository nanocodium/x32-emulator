#!/bin/sh
# raw distinct (src pc view issued addr) write tuples for addr regex in file
grep '^WT' "$1" | grep -E "addr=($2) " | awk '{print $4,$5,$6,$7,$8}' | sort | uniq -c | sort -rn | head -${3:-30}
echo "-- last values:"
grep '^WT' "$1" | grep -E "addr=($2) " | tail -${4:-6}
