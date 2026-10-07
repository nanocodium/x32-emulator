#!/bin/sh
# Integration check: real firmware must keep servicing DMA, not just boot.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
F=${1:-"$ROOT/../firmware/X32_Firmware_4.13.update"}
cmake --build "$ROOT/build"
for m in mixdsp_image_48k_2 fxdsp_image_48k_2; do
    output=$("$ROOT/build/x32emu" dsp-run "$F" --member "binary/$m" \
        --steps 8000000 --sample-steps 5541 --rx-tone)
    printf '%s\n' "$output"
    printf '%s\n' "$output" | awk '
        /stopped:/ { failed = 1 }
        /final pc=/ { final = 1; if ($0 !~ /unsupported=0$/) failed = 1 }
        /interrupts_taken=/ {
            split($0, a, "interrupts_taken="); taken = a[2] + 0
        }
        /sport: frames=/ {
            # SP0A carries PCI -> P6I; other channels must not lose blocks
            # except SP1B on Mix, which the firmware parks after 2 blocks.
            if (match($0, /SP0A=[0-9]+/)) {
                sp0a = substr($0, RSTART + 5, RLENGTH - 5) + 0
            }
            parked_ok = ($0 ~ /SP1B=2($| )/) || ($0 !~ /SP1B=/)
        }
        END {
            if (failed || !final || taken < 20 || taken != sp0a || !parked_ok) {
                print "FAIL: DMA interrupts must continue and all be serviced"
                exit 1
            }
            print "PASS: sustained firmware DMA interrupt servicing"
        }'
done
