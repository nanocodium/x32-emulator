#!/bin/sh
# Record the real ARM firmware's CSPI1 (DSP bus) stream while the CH1 fader
# is moved over OSC. Output: run4/rec_fader.txt ("t_ns cs word reply").
cd /mnt/d/x32/emulator/run4 || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
sleep 1
rm -f rec_fader.txt
X32_CSPI_REC=rec_fader.txt /root/qemu/build/qemu-system-arm -M imx25-pdk \
    -kernel dcpapp.elf -display none -serial file:rec_fader_serial.log \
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
# The DSPs are booted ~16.5 s (virtual) after start and the runtime DSP
# stream starts after that; move the fader only once it is running.
sleep ${SETTLE:-45}
python3 /mnt/d/x32/emulator/tools/osc_fader_steps.py 127.0.0.1 10023 ${HOLD:-8}
python3 /mnt/d/x32/emulator/tools/hmp_wsl.py 4592 "quit" >/dev/null 2>&1
sleep 2
pkill -9 -x qemu-system-arm 2>/dev/null
wc -l rec_fader.txt
awk '{print $2}' rec_fader.txt | sort | uniq -c
