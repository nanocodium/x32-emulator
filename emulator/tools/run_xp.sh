#!/bin/sh
# Run patched QEMU, then read object region words via HMP xp.
cd /mnt/d/x32/emulator/run4 || exit 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -monitor tcp:127.0.0.1:4557,server,nowait \
    -serial file:xprun.log \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd.img \
    -no-reboot >/dev/null 2>&1 &
QPID=$!
sleep 12
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4557 \
    "xp/8wx 0x801a7b20" \
    "xp/8wx 0x801a7b48" \
    "xp/24wx 0x801a7b70" \
    "xp/8wx 0x801a7e04" \
    "xp/8wx 0x801a7e88" \
    "xp/4wx 0x8016c380"
kill $QPID 2>/dev/null
sleep 1
echo "--- serial ---"
cat xprun.log
