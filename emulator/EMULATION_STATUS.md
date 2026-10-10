# EMULATION_STATUS — Behringer X32 Emulator

Legend: **FULL** = real firmware successfully exercises the hardware end-to-end.
**PARTIAL** = firmware interacts with a real model, but the required end-to-end behaviour is not proven.
**STUB** = interface exists / is sketched; firmware-visible behaviour not implemented.
**BROKEN** = known incorrect behaviour.
**UNKNOWN** = not investigated.

Last updated: full boot reached (corefs, FPGA, DSP stub) - firmware runs its
RTOS idle task and enters GUI/board enumeration.

| Subsystem | Status | Notes |
|---|---|---|
| ARM CPU (i.MX25, ARM926EJ-S) | PARTIAL | QEMU `imx25-pdk` executes the real `dcpapp.bin`; MMU runs; guest serial works. Still QEMU's CPU, not project-owned. |
| i.MX25 peripherals | PARTIAL | UART, CCM, GPIO, I2C, timers (QEMU) + project devices: **eSDHC (new)**, **CSPI ×3 (new)**. IIM not modelled. |
| Boot | FULL | Firmware passes configuration (bootloader hand-off blob), mounts corefs, loads preferences (`Pfactory`), GUI resources (24.1 MB), boots the FPGA and both DSPs, creates/populates userfs, enumerates boards and settles in the RTOS idle task (WFI). |
| SD storage | PARTIAL | Project `fsl_esdhc` implements the Freescale register set and streams PIO data. Firmware mounts/reads/writes the card; userfs is created on SDC.2 (p3) and corefs is read from SDC.1 (p2). Persistence verified: console state (e.g. channel names) survives full reboots via the on-card userfs. Allocation/fragmentation behaviour beyond this not verified. |
| corefs filesystem | FULL | Format reversed from the mount/open code; `tools/mk_corefs.py` builds a valid image (label, dirents, MD5 layout, rolling-cipher files) from the update's 197 members; firmware mounts it and loads prefs/resources/FPGA/DSP images from it. |
| USB | STUB | Not reached yet. |
| Ethernet (FEC) | PARTIAL | QEMU imx_fec + lan9118 PHY with user networking: link up, guest obtains 10.0.2.15 via DHCP, UDP works. PHY registers 17/18/27/31 unimplemented in QEMU (reg 18 warning only). |
| GUI / display | PARTIAL | Correct 800x480 scanout from 8-bit indexed RAM at 0x83F00000, stride 1024. `x32_panel` captures LCDC registers and the firmware palette at 0x53FBC800, fixing colors and horizontal compression. Fresh capture: `run4/graphics_fixed.png`. VNC and HMP screendump work; full LCDC timing, interrupts and overlays remain unmodeled. |
| Surface core MCU | STUB | Firmware reports `Board #1/2/3: n/a` and continues; MCU protocol/slaves not modelled. |
| Left/middle/right fader MCUs | STUB | ditto. |
| Channel-edit MCUs | STUB | ditto. |
| Motor faders / buttons / encoders / LEDs / scribble strips | STUB | No surface model yet. |
| Mix SHARC (ADSP-21371) | RUNS + real ARM parameters + traced CH1 path (2026-10-10: RX→strip PCM verified live through EQ; fader target/working gains slew settled 0.998875→0.0994389; TX silent except raw passthrough + muted-slot DC because the recorded console is unrouted (blank SD/factory state): channel outputs → null sinks, Main buses unwritten, TX converters BTF-skip. No emulator bug; every mechanism PRM/HWR-faithful. See BRINGUP_NOTES 2026-10-10 + `tools/dsp_fader_regress.sh`.) Older text below is partly superseded — see BRINGUP_NOTES retractions. |
| Mix SHARC (ADSP-21371), prior notes | RUNS (software core, DMA-driven) | `x32emu dsp-run` boots the real image from the IVT reset vector: main → 4 init calls → clears 2,097,152 words of external SDRAM → host-poll loop. With `--sample-steps 5541` (266 MHz/48 kHz) all 8 SPORTs run chained ping-pong DMA (64-word blocks, 8 TDM slots × 8 samples, buffers/TCBs in 0xB8000-0xB88FF); only SPORT0A sets PCI, which raises the real P6I block interrupt. 60M-step tone runs service 1305/1305 interrupts with zero unsupported instructions; the core reads every RX word and writes TX buffers each block. Measured default-patch baseline (`--rx-tone/--rx-freq/--rx-slot/--tx-cap`): SP4A carries a 16:1-decimated unity copy of input ch0 (100 Hz → −0.003 dB, alias-consistent at 1/4 kHz, all-zero on silence) plus a static `0x80000000` marker; even positions and SP0/SP2 stay zero (muted defaults). Firmware parks SPORT1B after 2 blocks (periodic CP=0 writes); the model honors this per the HWR chain-pointer semantics. Faithful SPI-slave model added (RX FIFO + SPISTAT + TX capture + `--spi-feed`); stock SPI handler `0x90850` provably never executes (no caller; P1I vector is bare RTI). Implemented: T1, T2, T3a, T4a, T5a (SRC field corrected), T6a (imm shift + mem move), T6b, T7a, T8, T9a, T11 (cond RTS/RTI + compute, delayed branches), T12a/b, T14, T15a, T17, T18, T19a, full single-function ALU/float/multiplier/shifter, multifunction families, circular-buffer DAG post-modify, unified PM/DM data RAM, CP-latch chain semantics. Not yet: T5 CDreg swap, T19 bit-reverse, 40-bit float precision, SIMD banking, external-port DMA (P9I never fires). NOT full-rate local audio: needs host parameters (see below). |
| FX SHARC (ADSP-21371) | RUNS (software core, DMA-driven) | Same path (reset → main 0x900A8 → clears 4,194,304 words → poll on `DM[0x99FCC]`). SPORT0-3 use 64-word blocks, SPORT5/6/7A 16-word blocks; SP0A PCI drives P6I. 60M steps service 1258/1258 interrupts, zero unsupported. FX TX silent everywhere (muted defaults, no host parameters). |
| FPGA | PARTIAL | `x32-fpga` on CSPI2: ECP5 READ_ID (`41111043`), STAT, config stream; DONE sensed on GPIO1.2 (raised by the machine). Bitstream not interpreted, so no real FPGA functions. |
| Analog inputs/outputs, AES50, expansion card, P16 | STUB | Not reached. |
| OSC / X32-Edit | PARTIAL | Real OSC server answers (`/xinfo` -> `10.0.2.15, X32-00-00-00, X32, 4.13`; `/info` -> `V2.07, osc-server`). Control verified: `/ch/01/config/name` and `/ch/01/mix/fader` set + read back, GUI updates live. Meter subscriptions/X32-Edit app compatibility not yet exercised. |
| DCP firmware loader | FULL | Native C++: container + member MD5 verification, 197/197 decrypt, extract, tamper/reseal; all historical versions decode. |
| Bootloader hand-off config | PARTIAL | Blob format reverse-engineered (`:CFG`+CRC-16/XMODEM+`:KEY=VAL:...`), injected by `x32emu run`; LCD/MDL/MAC keys accepted by firmware. |
| SD card bring-up aid | PARTIAL | `X32_CSPI_RX0=1` and similar bring-up env switches exist for probing only; defaults remain honest (missing hardware blocks). |

## How the machine is assembled

* QEMU `-M imx25-pdk` + project patches:
  * `hw/sd/fsl_esdhc.c` — Freescale eSDHC controller (XFERTYP/PRSSTAT/SYSCTL/IRQSTAT,
    PIO FIFO streaming, counted multi-block with auto-CMD12).
  * `hw/ssi/fsl_cspi.c` — i.MX25 CSPI controller (FIFO/STAT semantics, shifts
    each 32-bit TX word as 4 MSB-first bytes over the SSI bus).
  * `hw/ssi/x32_fpga.c` — Lattice ECP5 SPI slave on CSPI2 (READ_ID `41111043`,
    status, config-mode sink).
  * `hw/ssi/x32_dsp.c` — SHARC boot handshake stub on CSPI1 (answers `0x73E`
    to the boot handshake, ignores the LDR stream).
  * `patch_gpio.py` — holds GPIO1.2 (FPGA DONE) high 50 ms after reset.
  * `hw/display/x32_panel.c` — samples the GUI framebuffer at 0x83F00000
    into a QEMU display console (HMP `screendump` / VNC).
* `x32emu run <update>` injects the bootloader hand-off config at 0x78000000 and
  attaches a raw SD image (`--sd`) to the eSDHC.
* SD image layout (MBR, 4 partitions, 4/72/40/4 MB): `x32emu mk-sd` builds
  the card natively (byte-identical to the research tooling), p3 userfs is
  created by the firmware.

## Next work

1. Complete LCDC timing, interrupt and overlay behavior; feed the eventual
   native frontend from the correctly decoded indexed framebuffer and
   firmware palette. `x32_panel` supplies working 800x480 scanout.
0. (2026-10-10, supersedes 2026-10-08 item) SIMD done; CH1 path traced:
   RX→input→strip PCM is live, fader gains slew settled, but NO audio PCM
   follows the fader in steady state (W1/W2 RMS bit-identical) and TX is
   silent-but-passthrough. Root cause is console state, not emulation:
   blank SD → factory defaults route nothing to Main (null sinks,
   unwritten Main buses, BTF-muted TX slots); ST/on/master/mono/mlevel/bus
   OSC toggles demonstrably do not rewrite DSP tables. NEXT: establish a
   routed scene (SD scene content/load path, or output-patch/mute-group OSC
   nodes) and flip `EXPECTED_DB_W1W2_999E2` in `tools/dsp_fader_regress.sh`
   to -20.05. Then live QEMU<->DSP co-sim.
   See BRINGUP_NOTES.md "2026-10-10" (retracts TDM/numeric/overrun/divergence/BTF hypotheses).
2. (SUPERSEDED) ARM→DSP parameter delivery (localized 2026-10-07): the ARM
   runtime DSP driver (queue `0x8012B58C` → flush `0x80135720` → sender
   `0x801356AC` → CSPI1) provably never executes — 9 working GDB
   breakpoints, zero hits over 100s+ of confirmed fader/mute/EQ/bus/FX/
   scene OSC activity; zero post-boot CSPI1 words either direction; DSP
   flag `0x801A8F08` stuck at 1; DSP SPI handler `0x90850` has no caller.
   OpenX32's `*`/`#` protocol does NOT appear on the wire; do not implement
   it as the stock protocol. Next: find the node→DSP-sync trigger (callers
   of the node-sync methods at `0x80036F2C`/`0x80037660`, DSP-ready gating)
   using late-attached GDB (`tools/rsp_bpn.py`, `run_dsp_wide.sh`,
   `run_dsp_variety.sh`); all guest scripting must run inside WSL.
   Remaining ISA gaps (secondary): T5 CDreg swap, T19 bit-reverse, 40-bit
   float precision, SIMD banking, external-port DMA.
3. Interpreting the FPGA bitstream or modelling configured FPGA behaviour
   (audio routing, AES50) behind the `x32-fpga` device.
4. Surface/expansion MCU buses: respond to board enumeration instead of `n/a`.
5. Exercise X32-Edit against the emulated console (meter subscriptions,
   scene/preset operations) and fill the remaining PHY registers (17/18/27/31).
