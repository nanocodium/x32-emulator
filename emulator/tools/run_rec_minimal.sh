#!/bin/sh
# Definitive bulk-scene test: fresh boot, coherent minimal routed scene via
# '/' bulk writes, then fader steps. Output: run4/rec_minimal.txt.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
rm -f rec_minimal.txt
X32_CSPI_REC=rec_minimal.txt /root/qemu/build/qemu-system-arm -M imx25-pdk \
    -kernel dcpapp.elf -display none -serial file:rec_minimal_serial.log \
    -monitor tcp:127.0.0.1:4592,server,nowait \
    -nic user,hostfwd=udp::10023-:10023 \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot >/dev/null 2>&1 &
for i in $(seq 1 30); do
    sleep 5
    if python3 /mnt/d/x32/emulator/tools/osc_probe.py 127.0.0.1 10023 2>/dev/null | grep -q xinfo; then
        echo "OSC up after ~$((i*5))s"; break
    fi
done
sleep ${SETTLE:-30}
python3 /mnt/d/x32/emulator/tools/osc_applyscene.py 127.0.0.1 10023 /mnt/d/x32/analysis/minimal_routed.scn ch/01/mix
sleep 5
python3 /mnt/d/x32/emulator/tools/osc_fader_steps.py 127.0.0.1 10023 ${HOLD:-6}
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4592 "quit" >/dev/null 2>&1
sleep 2
pkill -9 -x qemu-system-arm 2>/dev/null
wc -l rec_minimal.txt
