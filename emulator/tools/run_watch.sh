#!/bin/sh
cd /mnt/d/x32/emulator/run4 || exit 1
QEMU=/root/qemu/build/qemu-system-arm

pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1

echo "=== write watchpoint phase ==="
$QEMU -M imx25-pdk -kernel dcpapp.elf -display none -monitor none \
    -serial file:wpb.log -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd.img \
    -s -no-reboot > qemu_b.out 2>&1 &
B=$!
sleep 4
echo "pid=$B alive:"
ps -p $B -o pid,stat,comm 2>/dev/null || echo "not running"
echo "stderr:"; cat qemu_b.out
echo "listener:"; ss -ltn 2>/dev/null | grep 1234
python3 /mnt/d/x32/emulator/tools/rsp_watch3.py 0x801a7b80 1 20 1234
kill -9 $B 2>/dev/null
pkill -9 -x qemu-system-arm 2>/dev/null
echo done
