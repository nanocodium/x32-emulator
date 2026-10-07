#!/bin/sh
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
cd /mnt/d/x32/emulator/run4 || exit 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -serial file:dbg5.log -gdb tcp::1234 \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot >/dev/null 2>&1 &
sleep 6
pgrep -a qemu-system-arm | head -1
python3 /mnt/d/x32/analysis/gdbprobe.py
ls -la dbg5.log || echo NOFILE
pkill -9 -x qemu-system-arm 2>/dev/null
echo probedone
