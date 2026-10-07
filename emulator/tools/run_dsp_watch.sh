#!/bin/sh
# Watch ARM DSP-flag RAM while driving OSC; all inside WSL.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -serial file:dsp_watch_serial.log \
    -gdb tcp::1234 \
    -nic user,hostfwd=udp::10023-:10023 \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot >/dev/null 2>&1 &
echo "qemu pid $!"
sleep 50
python3 /mnt/d/x32/emulator/tools/osc_probe.py 127.0.0.1 10023
python3 /mnt/d/x32/emulator/tools/rsp_watch.py 801a8f08 4 80 > dsp_watch_bp.log 2>&1 &
BPID=$!
sleep 8
python3 /mnt/d/x32/emulator/tools/osc_control_test.py 127.0.0.1 10023
python3 /mnt/d/x32/emulator/tools/osc_sub_test.py 127.0.0.1 10023
python3 /mnt/d/x32/emulator/tools/osc_control_test.py 127.0.0.1 10023
wait $BPID
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
echo "=== watch ==="
cat dsp_watch_bp.log
tail -2 dsp_watch_serial.log
