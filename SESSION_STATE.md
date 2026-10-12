# Session State — X32 Full Hardware Emulator

Repo: https://github.com/nanocodium/x32-emulator (private)
Checkpoint date (UTC): 2026-10-07
Layout on disk: repo root == `D:\x32` (Windows) == `/mnt/d/x32` (WSL)

## What this is

Full-system, hardware-accurate Behringer X32 emulator: real `dcpapp.bin`
(ARM, i.MX25 in QEMU), real Mix/FX SHARC DSP images (native `x32emu`
interpreter), FPGA/SD/GPIO/LCDC models. No fake audio, no mock UI.
Docs of record: `emulator/BRINGUP_NOTES.md`, `emulator/EMULATION_STATUS.md`.

## Verified state (all evidence-backed, see BRINGUP_NOTES.md)

1. **DSPs RUN (DMA-driven), not FUNCTIONAL.** `tools/dsp_sport_regress.sh`
   passes: Mix 132/132 P6I, FX 85/85, 0 unsupported. SPORT1B parking is
   intentional firmware behavior — do not "fix".
2. **ARM→DSP runtime path is DORMANT (the blocker).** After boot
   (LDR + handshakes OK), CSPI1 carries exactly one word `0x80`, then
   silence — across fader/mute/EQ/bus/FX/scene OSC activity. 9 working
   GDB breakpoints across queue (`0x8012B58C`) / flush (`0x80135720`) /
   sender (`0x801356AC`) / callers: zero hits in 100s+. Flag
   `0x801A8F08` = 1, never written. DSP SPI handler `0x90850` has no
   caller. OpenX32 `*`/`#` protocol does NOT appear on the wire.
3. **Audio baseline measured.** `--tx-cap`/`--rx-slot`/`--rx-freq` +
   `analysis/audio_probe.py`: SP4A carries 16:1-decimated unity copy of
   input ch0 (100 Hz → −0.003 dB); SP0/SP2 silent (muted defaults);
   FX silent. Looks like a meter/monitor uplink, not the mix bus.
4. **Graphics fixed.** 800×480 indexed framebuffer + LCDC palette
   (`emulator/run4/graphics_fixed.png`).

## UPDATE 2026-10-08 (latest; supersedes "Verified state" items 2/3 below)

- ARM→DSP path FIXED: QEMU CSPI had no IRQ + QEMU AVIC dropped level
  sources on vector reads. ARM FIQ streaming engine now runs continuously.
- Real SHARC SPI-slave boot works for both images (`dsp_spiboot_regress.sh`).
- Fader proof chain: OSC → ARM → CSPI1 (DM 0xC088E 0.998875→0.0994389,
  bit-exact X32 law) → DSP ISR writes DM → DSP smoother 0.99887→0.09999.
- SIMD DONE (PEy lane updates odd gains). NEXT: find why outputs don't follow the fader (multitone probe shows harmonic, nonlinear spectra): check TDM sample format / FLOAT-FIX scaling, MRF vs MRB split, 40-bit floats. Rerun
  `x32emu dsp-replay emulator/run4/rec_fader.txt 0 --mark-ms 70000` and
  expect an output TX slot to drop ~20 dB. Then live QEMU<->DSP co-sim.
- 3 earlier conclusions retracted (dormant chain, SP1B parking, SP4A
  baseline) — see BRINGUP_NOTES.md "2026-10-08".

## UPDATE 2026-10-10 (latest; supersedes the 2026-10-08 NEXT)

CH1 signal path traced with storage-level read/write tracing (`--wtrace`,
`--trace-range`+regs, `--peek-rms`, `--dump-pm`): RX 0xB8000 -> 0x99150+
-> 0xC0E54 (0.29) -> strip/EQ+gain 0x90376 -> 0x999E2/999E4 (0.31,
pre-gain). Fader control settled: 0xC088E 0.998875->0.0994389, 0xE0ED3
0.99887->0.099439. Steady-state W1/W2 RMS bit-identical everywhere: the
fader moves NO audio PCM. TX = raw passthrough (SP4A, ignores fader) +
muted-slot -1.0 DC; SP5A/SP7 silent. Root cause = recorded console state
(blank SD -> factory defaults route nothing to Main: null sinks, unwritten
Main buses c19c4/c1a14, BTF-muted TX), NOT an emulator bug (all mechanisms
PRM/HWR-verified; zero unsupported). ST/on/master OSC toggles proven
DSP-inert for tables (byte-identical recs; only c088c params move).
Recordings added: `run4/rec_routed.txt`, `run4/rec_sweep.txt`.
Regression: `tools/dsp_fader_regress.sh` PASSES (deterministic; forward-
compatible: flip EXPECTED_DB_W1W2_999E2 to -20.05 once routed).
NEXT: establish a routed scene (SD scene? output-patch/mute-group OSC?)
and prove fader->TX. See BRINGUP_NOTES.md "2026-10-10".

## UPDATE 2026-10-12 (latest; supersedes the NEXT above)
- Bulk minimal scene CLOSED the loop (`emulator/tools/run_rec_minimal.sh`
  -> `run4/rec_minimal.txt`, 13 `/` lines from
  `analysis/minimal_routed.scn`, fader 0.75->0.375): same 15 WR addrs,
  only e0e32+0x00 + c088c move; replay TX deltas +0.00 dB everywhere.
  No further configuration experiments per Phase-3 stop condition.
- Methodology (binding): GDB `?` pauses the VM (HMP `cont` to resume);
  ELF VA = file + 0x7FFFF000 (prior file offsets +0x1000); CPU
  watchpoints miss the payload writer (DMA/shadow hypothesis open).
- Clean exec-BP negatives (running VM, landed flips): builder
  0x8003561C/0x80035724 and node-sync 0x80036EDC/0x80037614/0x800375A4,
  0 hits each. FIQ queue mapped (58 entries; e0e32->0x81D62258,
  e0d39->0x81D61E44); cs1 = FX channel (23%; small controls cs1-bound).
- NEXT: ARM table-generation path (r5/builder inputs) via static RE
  with corrected mapping, or SD/console-UI load path. No forced DSP
  state, no regression changes (still no genuine PCM).
- Live QEMU: quit after rec_minimal (relaunch via `analysis/qbg.sh`).

## (older) Immediate next step

Find the node→DSP-sync trigger: callers of the node-sync methods at
`0x80036F2C` / `0x80037660` (enclosing funcs `0x80036EDC` / `0x80037614`,
vtable refs at `0x8014BB20`/`0x8014BB38`, sync-all `0x80037AC4` called
once from boot init `0x800087E4`). Key open question: does DSP sync-all
produce sends at boot, and what gates runtime queue entries?

Next experiment (script ready): `emulator/tools/run_dsp_wide.sh` —
QEMU frozen at reset (`-S`), GDB breakpoints set before release, full
boot coverage of send funcs `0x8013541C`/`0x8013551C`. **Caveat:** the
last two `-S` runs stalled at `Resources use...` with 0 DSP words.
Unknown whether `-S`/early-attach breaks boot or this is the known
flaky-boot behavior (also seen once without GDB). If it stalls again:
retry without `-S` (proven safe late-attach), then add `-S` back once
to compare.

## Environment / commands (all guest scripting runs inside WSL)

- WSL: `wsl -u root -e sh <script>` (systemd warning is harmless).
  Windows Python CANNOT reach fresh WSL ports — use WSL `python3`.
- Rebuild QEMU: `wsl -u root -e sh /mnt/d/x32/emulator/qemu/build_qemu.sh`
- Rebuild x32emu: `wsl -u root -e sh -c "cd /mnt/d/x32/emulator && cmake --build build"`
- DSP regress: `wsl -u root -e sh /mnt/d/x32/emulator/tools/dsp_sport_regress.sh`
- GUI/VNC: `wsl -u root -e sh /mnt/d/x32/emulator/tools/run_gui.sh` → VNC localhost:5900, OSC udp:10023
- GDB: QEMU `-gdb tcp::1234` (no `-S` unless experimenting); scripts:
  `emulator/tools/rsp_bpn.py`, `rsp_watch.py`, `rsp_bptest2.py` (BP-WORKS proof)
- Analysis scripts needing capstone network through SDK: `analysis/arm_*.py`
  (run with Windows `python`), output `*_out.txt` files.

## Large files (Git LFS)

`emulator/run/*.img` (8× 128 MB SD images) and `emulator/run/inasm.log`
(74 MB) are LFS-tracked. SD images are regenerable via `x32emu mk-sd`
(see BRINGUP_NOTES.md); `run/sd_core.img` is the boot image used by all
run scripts.
