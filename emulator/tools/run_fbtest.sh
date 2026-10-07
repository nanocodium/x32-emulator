#!/bin/sh
# Test a single HMP pmemsave with full output.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -monitor tcp:127.0.0.1:4572,server,nowait \
    -serial file:fb_test.log \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot >/dev/null 2>&1 &
sleep 10
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4572 "pmemsave 0x83f00000 1048576 /tmp/fb_f.bin"
ls -la /tmp/fb_f.bin 2>/dev/null || echo "no file"
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
