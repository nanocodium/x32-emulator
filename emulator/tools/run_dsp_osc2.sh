#!/bin/sh
# Boot with DSP traffic logging; wait for OSC readiness; drive controls.
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
rm -f dsp_osc2.log
X32_DSP_LOGTRAFFIC=1 /root/qemu/build/qemu-system-arm -M imx25-pdk -kernel dcpapp.elf \
    -display none -serial file:dsp_osc2_serial.log \
    -nic user,hostfwd=udp::10023-:10023 \
    -drive if=sd,index=0,format=raw,file=/mnt/d/x32/emulator/run/sd_core.img \
    -no-reboot > dsp_osc2.log 2>&1 &
for i in $(seq 1 36); do
    sleep 10
    if python3 /mnt/d/x32/emulator/tools/osc_probe.py 127.0.0.1 10023 2>/dev/null | grep -q xinfo; then
        echo "OSC ready after ~$((i*10))s"
        break
    fi
done
python3 /mnt/d/x32/emulator/tools/osc_control_test.py 127.0.0.1 10023
sleep 5
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
python3 /mnt/d/x32/emulator/tools/analyze_dsp_traffic.py dsp_osc2.log
tail -3 dsp_osc2_serial.log
