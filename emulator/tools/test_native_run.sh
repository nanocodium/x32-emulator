#!/bin/sh
# Test the native tool's interactive run (VNC + OSC) end to end.
cd /mnt/d/x32/emulator || exit 1
pkill -9 -x qemu-system-arm 2>/dev/null
rm -rf runNative && mkdir -p runNative
sleep 1
python3 - <<'PY' &
import subprocess, time
# placeholder (we just need qemu launched via x32emu below)
PY
/mnt/d/x32/emulator/build/x32emu run /mnt/d/x32/firmware/X32_Firmware_4.13.update \
    --sd /mnt/d/x32/emulator/run/sd_native.img \
    --workdir /mnt/d/x32/emulator/runNative \
    --timeout 60 --gui > runNative/x32emu.out 2>&1 &
XPID=$!
sleep 35
echo "--- OSC probe ---"
python3 /mnt/d/x32/emulator/tools/osc_probe.py 127.0.0.1 10023 | head -4
wait $XPID
echo "--- x32emu output (tail) ---"
tail -12 runNative/x32emu.out
echo "--- serial (tail) ---"
tail -6 runNative/serial.log
