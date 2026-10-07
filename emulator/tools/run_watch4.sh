#!/bin/sh
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
ps -ef | grep qemu-system | grep -v grep
cd /mnt/d/x32/emulator/run4 || exit 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -monitor none -serial file:wp8.log \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd.img \
    -S -s -no-reboot > qemu_s.out 2>&1 &
sleep 3
cat qemu_s.out
python3 /mnt/d/x32/emulator/tools/rsp_watch5.py 0x801a7b80 1 30
sleep 1
pkill -9 -x qemu-system-arm 2>/dev/null
echo done
