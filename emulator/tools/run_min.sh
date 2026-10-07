#!/bin/sh
pkill -x qemu-system-arm 2>/dev/null
sleep 1
cd /mnt/d/x32/emulator/run4 || exit 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -monitor none -serial file:wp4.log \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -S -s -no-reboot > qemu_gdb2.out 2>&1 &
sleep 3
echo "--- probe minimal on 1234 ---"
python3 /mnt/d/x32/emulator/tools/rsp_catch2.py
pkill -x qemu-system-arm 2>/dev/null
echo done
