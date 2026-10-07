#!/bin/sh
# Boot to GUI, dump framebuffer candidates over the gdbstub.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -serial file:fb_boot2.log \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -s -no-reboot >/dev/null 2>&1 &
sleep 12
python3 /mnt/d/x32/emulator/tools/rsp_dump_mem.py 83f00000 100000 /tmp/fb_f.bin
sleep 20
python3 /mnt/d/x32/emulator/tools/rsp_dump_mem.py 83f00000 100000 /tmp/fb_f2.bin
python3 /mnt/d/x32/emulator/tools/rsp_dump_mem.py 83e00000 100000 /tmp/fb_e2.bin
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
cp /tmp/fb_f2.bin fb_f.bin 2>/dev/null
cp /tmp/fb_e2.bin fb_e.bin 2>/dev/null
ls -la fb_f.bin fb_e.bin 2>/dev/null
python3 /mnt/d/x32/emulator/tools/fbstats.py fb_f.bin 2>/dev/null
echo "--- serial ---"
tail -8 fb_boot2.log
