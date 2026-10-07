#!/bin/sh
# Boot with user-mode networking; observe PHY/network bring-up.
cd /mnt/d/x32/emulator/run4 || exit 1
rm -f net_unimp.log
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -monitor tcp:127.0.0.1:4592,server,nowait \
    -serial file:net_boot.log \
    -nic user,hostfwd=udp::10023-:10023 \
    -d unimp,guest_errors -D net_unimp.log \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot >/dev/null 2>&1 &
sleep 60
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
echo "--- serial ---"
cat net_boot.log
echo "--- net log (unique, last 30) ---"
sort net_unimp.log 2>/dev/null | uniq -c | sort -rn | head -20
