#!/bin/sh
# Try pmemsave variants and physical reads.
cd /mnt/d/x32/emulator/run4 || exit 1
rm -f fb_f.bin fb_v2.bin fb_v3.bin
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -monitor tcp:127.0.0.1:4573,server,nowait \
    -serial file:fb_test2.log \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot >/dev/null 2>&1 &
sleep 12
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4573 \
    "xp/8wx 0x83f00000" \
    "pmemsave 0x83f00000 1048576 fb_v2.bin" \
    "pmemsave 0x83f00000 1048576 \"fb_v3.bin\""
ls -la fb_v2.bin fb_v3.bin 2>/dev/null || true
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
