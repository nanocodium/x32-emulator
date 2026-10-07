#!/bin/sh
# Scene persistence test: boot A saves, boot B loads.
cd /mnt/d/x32/emulator/run4 || exit 1
run_qemu() {
    /root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
        -display none -monitor tcp:127.0.0.1:4598,server,nowait \
        -serial file:$1 \
        -nic user,hostfwd=udp::10023-:10023 \
        -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
        -no-reboot >/dev/null 2>&1 &
}

pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
echo "=== boot A: save scene ==="
run_qemu scene_a.log
sleep 35
python3 /mnt/d/x32/emulator/tools/osc_scene_test.py save
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 3

echo "=== boot B: load scene ==="
run_qemu scene_b.log
sleep 35
python3 /mnt/d/x32/emulator/tools/osc_scene_test.py load
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
