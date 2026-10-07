#!/bin/sh
# Run patched QEMU and dump the .bss object region around the FM gate.
cd /mnt/d/x32/emulator/run4 || exit 1
rm -f /tmp/fm.bin fm.bin
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -monitor tcp:127.0.0.1:4556,server,nowait \
    -serial file:fmrun.log \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd.img \
    -no-reboot >/dev/null 2>&1 &
QPID=$!
sleep 12
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4556 \
    "pmemsave 0x80160000 1048576 /tmp/fm.bin"
kill $QPID 2>/dev/null
sleep 1
cp /tmp/fm.bin fm.bin 2>/dev/null && ls -la fm.bin || echo "no dump"
echo "--- serial ---"
cat fmrun.log
