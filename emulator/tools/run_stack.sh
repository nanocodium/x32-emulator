#!/bin/sh
# Boot 20 s, then dump the stack at the halt.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -monitor tcp:127.0.0.1:4564,server,nowait \
    -serial file:stack_run.log \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot >/dev/null 2>&1 &
sleep 20
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4564 \
    "info registers" \
    "xp/64wx 0x80204aa0"
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
echo "--- serial ---"
cat stack_run.log
