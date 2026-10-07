#!/bin/sh
# Boot to idle, then dump both candidate framebuffers.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -monitor tcp:127.0.0.1:4571,server,nowait \
    -serial file:fb_boot.log \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot >/dev/null 2>&1 &
sleep 10
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4571 \
    "pmemsave 0x83e00000 1048576 /tmp/fb_e.bin" \
    "pmemsave 0x83f00000 1048576 /tmp/fb_f.bin" \
    "xp/16wx 0x53fbc000" \
    "xp/16wx 0x53fbc0c0" 2>/dev/null | tail -6
sleep 25
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4571 \
    "pmemsave 0x83e00000 1048576 /tmp/fb_e2.bin" \
    "pmemsave 0x83f00000 1048576 /tmp/fb_f2.bin" 2>/dev/null | tail -2
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
cp /tmp/fb_e2.bin fb_e.bin 2>/dev/null
cp /tmp/fb_f2.bin fb_f.bin 2>/dev/null
ls -la fb_e.bin fb_f.bin
echo "--- serial ---"
cat fb_boot.log
