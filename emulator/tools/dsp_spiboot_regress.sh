#!/bin/sh
# Real SPI-slave boot regression: boot each DSP image from the boot-ROM
# reset state by clocking the raw LDR stream in at the ARM's real CSPI1
# rate, then send the ARM's verification frame after the ARM's 100 ms
# delay. The firmware's own SPI ISR (installed by the kernel's final init)
# must answer the 6th word with 0x0000073E, and the IVT P1I slot must hold
# the JUMP to the image's SPI ISR (Mix 0x9084F, FX 0x90E75).
set -u
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
F=${1:-"$ROOT/../firmware/X32_Firmware_4.13.update"}
cmake --build "$ROOT/build" >/dev/null
rc=0
for spec in mixdsp_image_48k_2:063e0009084f fxdsp_image_48k_2:063e00090e75; do
    m=${spec%%:*}
    want=${spec##*:}
    out=$("$ROOT/build/x32emu" dsp-run "$F" --member "binary/$m" --spi-boot \
        --spi-handshake --spi-hs-delay 3300 --steps 140000000 2>&1)
    printf '%s\n' "$out" | grep -E 'final pc|IVT|handshake|differing|stopped'
    p1i=$(printf '%s\n' "$out" | sed -n 's/.*P1I @0x90030: \([0-9a-f]*\).*/\1/p')
    last=$(printf '%s\n' "$out" | sed -n 's/.*handshake replies.* \([0-9a-f]*\)$/\1/p')
    if [ "$p1i" = "$want" ] && [ "$last" = "0000073e" ] && \
       ! printf '%s\n' "$out" | grep -q 'stopped:'; then
        echo "PASS: $m booted via SPI, P1I=$p1i, verify reply=$last"
    else
        echo "FAIL: $m (P1I=$p1i want $want, reply=$last)"
        rc=1
    fi
done
exit $rc
