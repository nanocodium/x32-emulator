#!/bin/sh
# Peek display globals and check SLCDC accesses.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -monitor tcp:127.0.0.1:4575,server,nowait \
    -serial file:glob_boot.log \
    -d unimp -D glob_unimp.log \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot >/dev/null 2>&1 &
sleep 15
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4575 \
    "xp/16wx 0x801fc880" \
    "xp/8wx 0x83f00000" 2>/dev/null | grep -a -E '^0000'
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
echo "--- 53fc unimp ---"
grep -a "53fc" glob_unimp.log | head -5
echo "--- all unimp ---"
cat glob_unimp.log
