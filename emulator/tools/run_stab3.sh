#!/bin/sh
# 3-minute stability run: sample CPU and serial at 60 s intervals.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -monitor tcp:127.0.0.1:4591,server,nowait \
    -serial file:stab3.log \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot >/dev/null 2>&1 &
for i in 1 2 3; do
    sleep 60
    echo "--- sample $i ---"
    python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4591 "info registers" 2>/dev/null | grep -a "R15="
done
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
echo "--- serial ---"
cat stab3.log
