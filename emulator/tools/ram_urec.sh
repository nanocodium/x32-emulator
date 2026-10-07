#!/bin/sh
cd /mnt/d/x32/emulator/run4 || exit 1
echo "== -urec paths =="
grep -a '/-urec' /tmp/ram_ascii.txt | sort -u | head -20
echo "== other dash roots =="
grep -aoE '/-[a-z]+' /tmp/ram_ascii.txt | sort -u | head -20
echo "== context around errorcode =="
OFF=$(grep -abo '/-urec/errorcode' ram.bin | head -1 | cut -d: -f1)
echo "offset=$OFF"
if [ -n "$OFF" ]; then
    START=$((OFF - 128))
    xxd -s "$START" -l 512 ram.bin
fi
