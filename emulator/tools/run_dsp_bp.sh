#!/bin/sh
# Boot with gdbstub; break on DSP queue+flush; exercise OSC; report hits.
# All guest-side scripting runs inside WSL (Windows cannot reach fresh ports).
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
/root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -serial file:dsp_bp_serial.log \
    -gdb tcp::1234 \
    -nic user,hostfwd=udp::10023-:10023 \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot >/dev/null 2>&1 &
echo "qemu pid $!"
sleep 45
python3 /mnt/d/x32/emulator/tools/osc_probe.py 127.0.0.1 10023
python3 /mnt/d/x32/emulator/tools/rsp_bp2.py 8012b58c 80135720 70 &
BPID=$!
sleep 5
python3 /mnt/d/x32/emulator/tools/osc_control_test.py 127.0.0.1 10023
sleep 20
python3 /mnt/d/x32/emulator/tools/osc_control_test.py 127.0.0.1 10023
wait $BPID
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
tail -2 dsp_bp_serial.log
