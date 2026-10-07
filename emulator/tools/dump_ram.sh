#!/bin/sh
# Run patched QEMU and dump 4 MB of guest RAM around the halt.
cd /mnt/d/x32/emulator/run4 || exit 1
rm -f /tmp/ram.bin ram.bin
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -monitor tcp:127.0.0.1:4555,server,nowait \
    -serial file:ramrun.log \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd.img \
    -no-reboot >/dev/null 2>&1 &
QPID=$!
sleep 12
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4555 \
    "pmemsave 0x80300000 4194304 /tmp/ram.bin"
kill $QPID 2>/dev/null
sleep 1
cp /tmp/ram.bin ram.bin 2>/dev/null && ls -la ram.bin || echo "no dump"
