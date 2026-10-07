#!/bin/sh
# Boot, subscribe meters + drive params, check for ANY DSP traffic.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
rm -f dsp_meter.log
X32_DSP_LOGTRAFFIC=1 /root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -serial file:dsp_meter_serial.log \
    -nic user,hostfwd=udp::10023-:10023 \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot > dsp_meter.log 2>&1 &
echo "qemu pid $!"
sleep 50
python3 /mnt/d/x32/emulator/tools/osc_probe.py 127.0.0.1 10023
python3 /mnt/d/x32/emulator/tools/osc_meter_test.py 127.0.0.1 10023
python3 /mnt/d/x32/emulator/tools/osc_variety.py 127.0.0.1 10023
sleep 10
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
python3 /mnt/d/x32/emulator/tools/analyze_dsp_traffic.py dsp_meter.log
tail -2 dsp_meter_serial.log
