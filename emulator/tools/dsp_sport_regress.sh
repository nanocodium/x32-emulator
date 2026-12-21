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
            # SP0A carries PCI -> P6I. Every active channel must keep pace
            # with SP0A. (The former "SP1B parks after 2 blocks" exception
            # was an emulator artifact: a filter-loop PM(I8,M14) store went
            # wild into CPSP1B because BIT CLR decoded as TGL; see
            # BRINGUP_NOTES.md.)
            if (match($0, /SP0A=[0-9]+/)) {
                sp0a = substr($0, RSTART + 5, RLENGTH - 5) + 0
            }
            rest = $0
            lag = 0
            while (match(rest, /SP[0-7][AB]=[0-9]+/)) {
                v = substr(rest, RSTART, RLENGTH)
                split(v, kv, "=")
                if (kv[2] + 0 < sp0a) lag = 1
                rest = substr(rest, RSTART + RLENGTH)
            }
        }
        END {
            # Both mixdsp and fxdsp enable P6I (SPORT DMA, 1 per block) and
            # P9I (EP0 delay-line DMA, 1 per block) -> taken is sp0a or 2*sp0a.
            if (failed || !final || taken < 20 || sp0a < 20 ||
                (taken != sp0a && taken != sp0a * 2) || lag) {
                print "FAIL: DMA interrupts must continue and all be serviced"
                exit 1
            }
            print "PASS: sustained firmware DMA interrupt servicing"
        }'
done
