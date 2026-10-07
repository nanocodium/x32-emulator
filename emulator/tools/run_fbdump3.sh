#!/bin/sh
# Boot to GUI, dump framebuffer candidates with relative filenames.
cd /mnt/d/x32/emulator/run4 || exit 1
rm -f fb_f.bin fb_e.bin
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -monitor tcp:127.0.0.1:4574,server,nowait \
    -serial file:fb_boot3.log \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot >/dev/null 2>&1 &
sleep 45
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4574 \
    "pmemsave 0x83f00000 1048576 fb_f.bin" \
    "pmemsave 0x83e00000 1048576 fb_e.bin" 2>/dev/null | grep -a -c . >/dev/null
ls -la fb_f.bin fb_e.bin 2>/dev/null
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
python3 /mnt/d/x32/emulator/tools/fbstats.py fb_f.bin 2>/dev/null
python3 /mnt/d/x32/emulator/tools/fbstats.py fb_e.bin 2>/dev/null
echo "--- serial tail ---"
tail -5 fb_boot3.log
