#!/bin/sh
# Log unassigned (LCDC) accesses to find the base-register offsets.
cd /mnt/d/x32/emulator/run4 || exit 1
rm -f lcdc_unimp.log
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -serial file:lcdc_boot.log \
    -d unimp -D lcdc_unimp.log \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot >/dev/null 2>&1 &
sleep 20
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
echo "--- 53fbc accesses ---"
grep -a "53fbc" lcdc_unimp.log | sort | uniq -c | sort -rn | head -30
echo "--- 83f00000 writes ---"
grep -a "83f00000" lcdc_unimp.log | head -10
wc -l lcdc_unimp.log
