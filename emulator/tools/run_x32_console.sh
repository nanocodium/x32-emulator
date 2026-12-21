#!/bin/sh
# Launch the complete X32 emulator stack:
#   - Live dual-SHARC engine (Mix + FX ADSP-21371) over X32_DSP_SOCK
#   - Real ARM926 firmware (dcpapp.elf) in patched QEMU with VNC (:5932),
#     OSC (UDP 10023), SD corefs persistence, and bidirectional UART2 surface
#     control socket (X32_SURFACE_SOCK).
#
# Optional env overrides:
#   QEMU, X32EMU, WORK, TONE_CH (default 1), TONE_FREQ (default 1000),
#   TONE_AMP (default 0.25), AUDIO_OUT (macOS default coreaudio, else none),
#   WAV_OUT, VNC (default 0.0.0.0:32), OSC_PORT (default 10023), MON_PORT (4590), SD.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
X32EMU=${X32EMU:-"$ROOT/build/x32emu"}
if [ -z "${QEMU:-}" ]; then
    if [ -x "$HOME/qemu/build/qemu-system-arm" ]; then
        QEMU="$HOME/qemu/build/qemu-system-arm"
    else
        QEMU="/root/qemu/build/qemu-system-arm"
    fi
fi

ELF=${ELF:-"$ROOT/run4/dcpapp.elf"}
SD=${SD:-"$ROOT/run/sd_core.img"}
WORK=${WORK:-"/tmp/x32-console"}
DSP_SOCK="$WORK/dsp.sock"
SURF_SOCK="$WORK/surface.sock"
STATS="$WORK/stats.txt"
TONE_CH=${TONE_CH:-1}
TONE_FREQ=${TONE_FREQ:-1000}
TONE_AMP=${TONE_AMP:-0.25}
VNC=${VNC:-"0.0.0.0:32"}
OSC_PORT=${OSC_PORT:-10023}
MON_PORT=${MON_PORT:-4590}
PANEL=${PANEL:-1}
AUDIO_IN=${AUDIO_IN:-"auto"}
AUDIO_IN_DEV=${AUDIO_IN_DEV:-""}
AUDIO_OUT_DEV=${AUDIO_OUT_DEV:-""}
AUDIO_IN_CH=${AUDIO_IN_CH:-"1"}
WAV_OUT=${WAV_OUT:-""}
WAV_IN=${WAV_IN:-""}
OUT_TAP=${OUT_TAP:-"main"}
XUSB=${XUSB:-1}
XUSB_NAME=${XUSB_NAME:-""}
if [ -z "${AUDIO_OUT:-}" ]; then
    AUDIO_OUT="auto"
fi

while [ $# -gt 0 ]; do
    case "$1" in
        --panel) PANEL=1; shift ;;
        --no-panel) PANEL=0; shift ;;
        --audio-in) AUDIO_IN="$2"; shift 2 ;;
        --audio-in-dev) AUDIO_IN_DEV="$2"; shift 2 ;;
        --audio-out) AUDIO_OUT="$2"; shift 2 ;;
        --audio-out-dev) AUDIO_OUT_DEV="$2"; shift 2 ;;
        --audio-in-ch) AUDIO_IN_CH="$2"; shift 2 ;;
        --out-tap) OUT_TAP="$2"; shift 2 ;;
        --wav-out) WAV_OUT="$2"; shift 2 ;;
        --wav-in) WAV_IN="$2"; shift 2 ;;
        --xusb) XUSB=1; shift ;;
        --no-xusb) XUSB=0; shift ;;
        --xusb-name) XUSB=1; XUSB_NAME="$2"; shift 2 ;;
        --vnc) VNC="$2"; shift 2 ;;
        --list-audio)
            exec "$X32EMU" dsp-server --list-audio
            ;;
        -h|--help)
            echo "Usage: $0 [--panel|--no-panel] [--list-audio] [--audio-in coreaudio|none] [--audio-in-dev NAME] [--audio-out coreaudio|none] [--audio-out-dev NAME] [--audio-in-ch 1..32] [--wav-out PATH]"
            exit 0
            ;;
        *)
            echo "Unknown option: $1" >&2
            exit 2
            ;;
    esac
done

mkdir -p "$WORK"
rm -f "$DSP_SOCK" "$SURF_SOCK"

SRV_PID=""
PANEL_PID=""
cleanup() {
    if [ -n "$PANEL_PID" ]; then
        kill "$PANEL_PID" 2>/dev/null || true
    fi
    if [ -n "$SRV_PID" ]; then
        kill "$SRV_PID" 2>/dev/null || true
    fi
    rm -f "$DSP_SOCK" "$SURF_SOCK"
}
trap cleanup EXIT INT TERM

set -- dsp-server --sock "$DSP_SOCK" \
    --tone-ch "$TONE_CH" --tone-freq "$TONE_FREQ" --tone-amp "$TONE_AMP" \
    --audio-out "$AUDIO_OUT" --audio-in "$AUDIO_IN" --audio-in-ch "$AUDIO_IN_CH" \
    --out-tap "$OUT_TAP" --stats "$STATS"
if [ -n "$AUDIO_IN_DEV" ]; then set -- "$@" --audio-in-dev "$AUDIO_IN_DEV"; fi
if [ -n "$AUDIO_OUT_DEV" ]; then set -- "$@" --audio-out-dev "$AUDIO_OUT_DEV"; fi
if [ -n "$WAV_OUT" ]; then set -- "$@" --wav-out "$WAV_OUT"; fi
if [ -n "$WAV_IN" ]; then set -- "$@" --wav-in "$WAV_IN"; fi
if [ "$XUSB" = "1" ]; then set -- "$@" --xusb; fi
if [ -n "$XUSB_NAME" ]; then set -- "$@" --xusb-name "$XUSB_NAME"; fi

"$X32EMU" "$@" &
SRV_PID=$!

i=0
while [ ! -S "$DSP_SOCK" ] && [ "$i" -lt 100 ]; do
    sleep 0.05
    i=$((i + 1))
done

VNC_DISP=${VNC##*:}
case "$VNC_DISP" in
    ''|*[!0-9]*) VNC_PORT=5932 ;;
    *)
        if [ "$VNC_DISP" -lt 100 ]; then VNC_PORT=$((5900 + VNC_DISP)); else VNC_PORT=$VNC_DISP; fi
        ;;
esac

if [ "$PANEL" = "1" ] && [ -x "$ROOT/build/x32panel" ]; then
    "$ROOT/build/x32panel" --surface "$SURF_SOCK" --vnc "127.0.0.1:${VNC_PORT}" &
    PANEL_PID=$!
fi

echo "X32 console starting:"
echo "  VNC display : $VNC (port $VNC_PORT)"
echo "  OSC UDP     : 127.0.0.1:$OSC_PORT"
echo "  HMP monitor : tcp:127.0.0.1:$MON_PORT"
echo "  DSP socket  : $DSP_SOCK (out=$AUDIO_OUT in=$AUDIO_IN ch=$AUDIO_IN_CH, tone ch=$TONE_CH @ ${TONE_FREQ} Hz)"
echo "  Surface bus : $SURF_SOCK"
echo "  Panel UI    : $([ -n "$PANEL_PID" ] && echo "x32panel (pid=$PANEL_PID)" || echo "disabled")"
echo "  DSP stats   : $STATS"

X32_DSP_SOCK="$DSP_SOCK" X32_SURFACE_SOCK="$SURF_SOCK" \
"$QEMU" -M imx25-pdk -kernel "$ELF" \
    -vnc "$VNC" \
    -monitor "tcp:127.0.0.1:${MON_PORT},server,nowait" \
    -serial "file:${WORK}/serial.log" \
    -nic "user,hostfwd=udp::${OSC_PORT}-:10023" \
    -drive "if=sd,index=0,format=raw,file=${SD}" \
    -no-reboot
