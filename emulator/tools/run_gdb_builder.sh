#!/bin/sh
# Boot QEMU with GDB stub, observe ARM table builder (read-only), quit.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
/root/qemu/build/qemu-system-arm -M imx25-pdk \
    -kernel dcpapp.elf -display none -serial file:gdb_builder_serial.log \
    -monitor tcp:127.0.0.1:4592,server,nowait \
    -gdb tcp::1234 \
    -nic user,hostfwd=udp::10023-:10023 \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot >/dev/null 2>&1 &
for i in $(seq 1 30); do
    sleep 5
    if python3 /mnt/d/x32/emulator/tools/osc_probe.py 127.0.0.1 10023 2>/dev/null | grep -q xinfo; then
        echo "OSC up after ~$((i*5))s"; break
    fi
done
sleep 3
python3 /mnt/d/x32/emulator/tools/gdb_builder.py 100
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4592 "quit" >/dev/null 2>&1
sleep 2
pkill -9 -x qemu-system-arm 2>/dev/null
