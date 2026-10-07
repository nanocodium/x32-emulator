#!/bin/sh
ls -la /tmp/fb*.bin 2>/dev/null
for f in /tmp/fb_e.bin /tmp/fb_f.bin /tmp/fb_e2.bin /tmp/fb_f2.bin; do
    if [ -f "$f" ]; then
        python3 /mnt/d/x32/emulator/tools/fbstats.py "$f"
    fi
done
