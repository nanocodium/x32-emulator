# X32 Emulator — bring-up notes

## Stage 1 — DCP loader + first ARM boot

* `dcpapp.bin` = raw ARM little-endian image loaded at **0x80000000**.
* Booted under QEMU `-M imx25-pdk`.
* The application expects a **bootloader hand-off configuration blob in IRAM at
  `0x78000000`** and prints `Invalid or missing configuration` otherwise.

## Stage 2 — configuration, SD, persistent storage, first SPI traffic

### Bootloader hand-off blob

Reverse-engineered from the validation code at `0x80132384`:

```
":CFG" <4 uppercase hex digits of CRC-16/XMODEM(payload)> ":" <payload>
payload = "KEY=VALUE:KEY=VALUE:..."  (keys are searched as "KEY=")
```

Required keys and value formats observed:

| Key | Meaning | Value example |
|---|---|---|
| `LCD` | display configuration; parsed on commas; code calls LCD setup with 800×480 | `LCD=800,480,0,80` |
| `MDL` | console model string (also decides fader/panel variant) | `MDL=X32` |
| `MAC` | six comma-separated hex bytes | `MAC=00,11,22,33,44,55` |
| `DBG`, `TZ`, `MSDB` | optional feature flags | presence-based |

`x32emu run` builds this blob and loads it as a second ELF segment at 0x78000000.

### eSDHC (SD card controller)

The firmware driver speaks the **Freescale eSDHC** register set, not generic
SDHCI. QEMU's stock model therefore never saw commands. Project device
`hw/sd/fsl_esdhc.c` implements:

* XFERTYP (`0x0C`) command issue (CMD0/2/3/6/7/8/9/13/16/17/18/25/55/41...)
* BLKATTR (`0x04`), CMDARG (`0x08`), CMDRSP0..3 (`0x10..1C`)
* PRSSTAT (`0x24`): CINS, buffer read/write enables (driver polls 0x800 for
  reads and 0x400 for writes)
* SYSCTL (`0x2C`): resets self-clear; INITA self-clears
* IRQSTAT (`0x30`): CC/TC/BWR/BRR
* DATPORT (`0x20`) streaming PIO with block-boundary preload
* counted multi-block transfers with **automatic CMD12** (the driver never
  sends CMD12 itself)
* HOSTCAPBLT (`0x40`) = `0x07E20000`

Result: the firmware initialises the card, reads partition data and **writes**
its persistent storage. Serial prints `Pfactory uses 3210076 bytes`.

Observed card geometry from the driver: partition 3 accessed at byte offset
`0x04F00000`; the image in `run/sd.img` (MBR: 4/72/40/4 MB partitions) is
accepted. Note the firmware mutates the card (first-boot initialisation), so keep
a pristine copy if reproducible runs are needed.

### CSPI (i.MX25 SPI)

`0x50004000` is a CSPI (dtsi `fsl,imx25-cspi`); the firmware polls bit1 of
`0x14` for TX-ready and bits `[7:4]` of `0x1C` for RX FIFO occupancy.
Project device `hw/ssi/fsl_cspi.c` implements the controller and is wired at:

| Instance | Address | IRQ |
|---|---|---|
| CSPI1 | `0x43FA4000` | 14 |
| CSPI2 | `0x50004000` | 0 |
| CSPI3 | `0x50010000` | 13 |

With no SPI slaves attached the firmware blocks after its first transfer —
the honest "missing hardware" signal. With the explicit bring-up aid
`X32_CSPI_RX0=1` (zero responses) it proceeds and reveals its protocol:

```
ctrl=0x02040073  tx: 01 0b 00        (CS0)
ctrl=0x01741073  tx: 01 ff           (CS1)
ctrl=0x02040073  tx: 01 0e 00 00 ... (CS0, polled repeatedly)
```

That `01 0e 00 00` poll is the next dependency: an SPI slave (FPGA / SHARC DSP /
surface MCU — to be determined by which CS the board wires) must answer.

### Stage 3 — boot SPI bus (DSP protocol) and FPGA slave

All early-boot SPI traffic uses **CSPI2 @ 0x50004000** (the FPGA driver, DSP driver and
other io/ drivers all build frames through the same transfer routine). Chip-selects are
used to separate targets:

```
CS0  ctrl=0x02040073   tx 01 0b 00        (register transaction)
CS1  ctrl=0x01741073   tx 01 ff
CS0  ctrl=0x02040073   tx 01 0e 00 00 ... (polled)
```

The frames are built by the `io/dspio.cpp` style driver at `0x8012B21C`: each SPI word
is a **33-bit frame** (a leading bit plus 32 data bits), with register/command bytes
`0x0B` and `0x0E` observed. With no DSP answering, the firmware eventually enters a
GPIO4/EPIT2 reset/handshake loop (DSPs are held/reset and re-probed).

The FPGA detection is a **Lattice ECP5 `READ_ID`** (opcode `0xE0` + 7 dummy bytes)
expecting IDCODE `0x41111043` (LFE5U-25F). A project SPI slave `x32-fpga` implements
this and is attached to CSPI2; it has not been reached yet because boot stalls in the
DSP phase first.

Next: implement a SHARC SPI slave model for the 33-bit DSP protocol so the firmware's
DSP transactions succeed, then the FPGA probe/bitstream load path becomes reachable.

### Stage 4 — DSP protocol decoding and current boot limit

Boot now passes configuration and persistent storage and reaches the DSP phase.
The DSP I/O driver (`io/dspio.cpp`, `app/dfactory/*`) speaks over CSPI2 with
**33-bit frames**:

* command write: frame A = `[1 | cmd32]`, frame B = `[0 | data32]`
  (build at `0x8012A554`; first byte `0x01` = leading command bit)
* register read: frame A = `[1 | 0x80 | addr>>24 | addr>>16 | addr>>8 | addr]`,
  frame B = dummy; the 32-bit result is clocked back during frame B and parsed
  from receive bytes 1..4 (`0x8012A604`)
* reset/control bits live in a shadow register pushed with command `0x0E`
  (`0x8012B374`); boot commands use `0x0B` and 24/32-bit payloads
  (`0x8012B21C`, e.g. `9E 82 ..`, `9E 86 ..`, `9E 97 ..`, `9E BE ..`, `9E C1 ..`)

CSPI2 chip selects: CS0 (`ctrl=0x02040073`) and CS1 (`ctrl=0x01741073`).

After the DSP phase the firmware reaches `target_init` end and evaluates a
console-state object:

```
[0x80177014] -> +0x31C -> +0x1E4 -> obj;  field = *(uint32*) (obj + 0x3C)   via 0x800EA634
if (field == 0)  -> shutdown path:
    0x8013D06C, delay, 0x801312E0, delay, 0x8013B608, delay,
    write WDT (0x53FDC000) = 0x20, then spin at 0x80133BEC
```

With our current state that field is 0, so the firmware intentionally enables the
watchdog and halts (it expects a reset; QEMU's WDT does not reset the machine in
this configuration). The configured values are present (e.g. the model string
"X32" is at 0x801A79EC), so the next target is whatever initialises that
console-state field — most likely the model/hardware matching step after FPGA and
DSP detection.

### Stage 5 — console-state check analysis

The failing object is a parameter node of the `app/pfactory/params.cpp` class
(vtable `0x8015CAA0`). Runtime dump:

```
node 0x803E86BC: vtable=0x8015CAA0  name=0x8015BAA8 "state"
                 value/length candidates: +0x28=0x804A249C, +0x2C=0x11
                 field +0x10 = 0xEEEEEEC2 (heap poison: never initialised)
                 field +0x3C = 0            <-- the checked field
```

`target_init` chain: `[0x80177014] -> +0x31C -> +0x1E4 -> parent 0x803E8678
-> +0x2C -> node`. If `node+0x3C == 0` the firmware shuts down via WDT.

Diagnostic experiments performed:

* patched the guest image branch at `0x80133BBC` to always take the other path;
  that path loops 101 times waiting on the same object and still halts
  (`dspapp_patched.elf` in `run4/` is a throwaway diagnostic artifact).
* manual `system_reset` of the VM produced no second boot.
* diff of the working SD image against pristine shows the firmware wrote only
  **81 sparse bytes at offset 0x04F00000** (partition 3 start, the "factory"
  area) — it created a small header, not full factory content.

The parameter tree in RAM shows the checked node is `/-stat/urec/state`
(siblings: `/-stat/aes50/state`, `/-stat/tape/state`, `/-urec/sd1state`,
`/-urec/sd2state`, `/-urec/errorcode`, `/-urec/errormessage`). No runtime error
strings were referenced from RAM ("DSP boot failed", "FPGA boot failed" etc. are
absent), so the DSP/FPGA failure paths were not raised.

Interpretation: `/-stat/urec/state` is never assigned because the console state
was not established (empty userfs: no prefs/libs/default showfile loaded) and/or
the hardware/DSP phase did not report a healthy machine. Both target_init
branches converge on the same controlled shutdown.

Next steps:
1. Reverse the USERFS file record format (the write path when saving scenes /
   presets) so default files can be installed into the freshly formatted store
   (prefs/*.init, libs/*, styles/ablesque.rsrc.z from the update package).
2. Implement a SHARC SPI slave for the 33-bit protocol (CSPI2 CS0/CS1) so the
   DSP probe/boot reports healthy hardware — the other candidate for what
   assigns console state.

### Stage 6 — SD USERFS format discovered (firmware self-formats)

Diffing the working SD image against pristine showed the firmware writes a
complete filesystem directory at partition 3 offset `0x04F00000`:

```
"DCP USERFS 3.0 2014-01-22"           magic (28 bytes, NUL padded to 0x30)
+0x30 u32 = 3                          header version?
+0x34 u32 = 7                          entry count
+0x38 u32 = 0xE108                     bytes used?
+0x3C u32 = 0x4502BAFD                 checksum/CRC (scheme not yet identified)
```

followed by 64-byte entries: `name[0x30]`, `u16 type`, `u16 flags`, `u32 slots`,
`u32 size`:

| name | type | flags | slots | size |
|---|---|---|---|---|
| logo | 0 | 0 | 0 | 0x60000 |
| scene | 0 | 0 | 99 | 0x20000 |
| snippet | 0 | 0 | 99 | 0x20000 |
| libchan | 1 | 0 | 100 | 0x800 |
| libfx | 1 | 0 | 100 | 0x800 |
| librout | 1 | 0 | 100 | 0x1800 |
| libmon | 1 | 0 | 100 | 0x800 |

The application creates this directory itself when the partition is blank, so
the SD card is not the blocker for the console-state check. The store layout
(the same directory shape maps to the earlier `dcpapp` persistent-storage table)
is still valuable for later stages.

### Stage 7 — SD mapping, file-manager gate, corefs experiments

The FB layer (`libs/fb/fb_core.cpp`, `fb/fb.cpp`) carries the full mount message
set, which pins down the partition mapping (the MBR bootloader partition is not
mounted by the application):

```
Cannot initialize SD card / Cannot mount SD card / Invalid SD card partition table
Cannot mount corefs on SDC.1        -> MBR partition 2 (0x00600000 in our image)
Creating clean userfs on SDC.2      -> MBR partition 3 (0x04F00000)  [observed!]
DCP USERFS 3.0 2014-01-22
Cannot mount userfs on SDC.2 / Upgrading userfs on SDC.2
Temp partition too small / Cannot mount rawfs on temp partition
Cannot mount corefs on MSD / Cannot open corefile on MSD   (USB stick fallbacks)
```

Experiments:

* prebuilt a **plaintext DCP container** from the decrypted `binary/` members
  (`tools/pack_corefs.py`, 3.36 MB) and placed it at MBR p2 and p1 — the boot
  serial and the complete CSPI traffic are byte-identical to an empty card, so
  the corefs mount either fails silently or is not the DSP-image source at this
  stage.
* the `target_init` retry gate polls the **file-manager ready byte** at
  `0x801A7B80` (global FM object `0x801A7B70`, vtable `0x8015EF38`) for ~10 s,
  then takes the watchdog shutdown path. The byte lives in `.bss` and is never
  written in our run. A gdbstub write-watchpoint setup was built
  (`tools/rsp_watch*.py`) but the stub's behaviour was too unreliable to
  complete the experiment.

Additional detail: the FM constructor at `0x8011D208` stores the vtable and
zeroes the ready byte (`mov r3,#0; strb r3,[r4,#0x10]; strb r3,[r4,#0x64]`).
A diagnostic patch forcing `r3=1` in the constructor changed nothing (the byte is
cleared or the gate object is constructed elsewhere), so the setter must be a
later method call.

**Watchpoint result (definitive).** A working gdbstub client was built
(`tools/rsp_watch6.py`, run via `tools/run_min.sh` with `-S -s`). RSP packets
must use two ASCII hex digits for the checksum — a raw checksum byte corrupts
the stream (this was the earlier flakiness).

Watching `0x801A7B80` from reset produced exactly one kind of hit:

```
T05thread:01;watch:801a7b80
PC=0x800003a8 R0=0x801a7b80 R4=0x8016c380 LR=0x80000338
```

i.e. the startup `.bss` clear writes zeros to it. No other writer exists for
the entire boot. The application therefore never marks the file manager ready,
the `target_init` gate times out after ~10 s, and the watchdog shutdown path is
taken. The missing step is in the init chain that should mount corefs and set
this flag — it never executes in the current emulation.

Next steps:
1. Trace the FM open/mount methods at runtime (write watchpoint on 0x801A7B80)
   to find the step that should set the ready byte.
2. Implement the SHARC SPI slave so the DSP phase reports healthy hardware.
3. Stabilise the gdbstub watchpoint tooling (`tools/rsp_watch2.py`) — working
   variants exist; the stub interaction is timing sensitive.

### Debug switches (bring-up only)

| Env var | Effect |
|---|---|
| `X32_ESDHC_DEBUG` | log eSDHC commands/data |
| `X32_CSPI_DEBUG` | log CSPI transmit bytes |
| `X32_CSPI_RX0` | return zero responses on CSPI (probe aid) |

### Build

```
sh /mnt/d/x32/emulator/qemu/build_qemu.sh     # clones + patches + builds in WSL
```

The build applies, in order: `patch_qemu.py` (eSDHC), `patch_cspi.py`
(fsl_cspi, incl. the 4-bytes-per-word MSB-first shift fix), `patch_fpga.py`
(`x32-fpga` on CSPI2), `patch_gpio.py` (GPIO1.2 = FPGA DONE, deferred raise),
`patch_dsp.py` (`x32-dsp` stub on CSPI1).

## Full boot reached (corefs + FPGA + DSP)

The firmware now boots to its RTOS idle task and continues into the GUI
init/board enumeration. Serial at 60 s:

```
!X32 4.13-0-g2e3bea4e:release
Pfactory uses 3210076 bytes
Resources use 24119416 bytes
FPGA ID: 41111043
FPGA STAT: 00000000
Dfactory uses 1118084 bytes
Restoring console status FAILED
 21689 nodes
 33377676 bytes available, 54107 fragments allocated
Board #0: 4.13
Board #1: n/a
Board #2: n/a
Board #3: n/a
```

### corefs format (partition 2, SDC.1)

Reverse-engineered from the mount/open code (0x8011CA14/0x8011CEB8) and
verified against a synthesized image. Partition-relative 512-byte sectors:

* sector 0: `0x000` label (NUL-terminated, <= 87 chars), `0x058` u32 entry
  count N (1..9999), `0x05C` u32 sector count M (2..capacity), `0x060` 16
  zero bytes, `0x070` 16-byte MD5, then dirents from `0x080`.
* sectors 1+: 4 dirents per sector, zero padded. Dirents are 128 bytes:
  `0x00` name (`prefs/sysprefs`, `binary/fpga_image_48k_lattice`, ...),
  `0x58` u32 start sector, `0x5C` u32 size, `0x60` MD5 of the first 512
  plaintext bytes.
* directory hash: MD5 over all dirent sectors with slot 0x70 of sector 0
  replaced by MD5("DCP bootloader"); the result is stored at slot 0x70.
* file data: DCP rolling cipher (XTEA, 4 rounds, delta 0x9E3779B9), key =
  MD5(label || name || " - designed by Thomas Zint - "), one key step per
  8-byte block (k0 += b0, k1 += b1, ... where b0..b3 are the seed bytes of the
  file's start sector). The label "INTERNAL_DEVELOPMENT_VERSION_DO_NOT_
  DISTRIBUTE" selects a plaintext development FS.
* Building: the native tool now does this end to end:
  `x32emu mk-sd <firmware.update> <sd.img>` produces a byte-identical image
  (verified md5 `457fedfd78cc5dfa873926942e88459a` for 4.13) directly from the
  container, including all 197 package members
  (`libs/ prefs/ logo/ styles/ binary/`). The research tooling
  (`tools/mk_corefs.py`, decrypted tree) remains for experiments.

The full package is ~7.8 MB, 15292 sectors.

### FPGA path (CSPI2 @ 0x50004000)

* Reset via GPIO1 bit 30, then `E0` + 7 dummy bytes on CSPI2 (64-bit frame,
  ctrl `0x03F40073`) -> expect ID bytes `41 11 10 43`.
* Bitstream (`binary/fpga_image_48k_lattice`, 582673 B) streamed via the
  scatter loader (0x80135AB8), then `3C` status read ("FPGA STAT",
  0x80135E9C) and `26` command.
* DONE is sensed on **GPIO1 bit 2** (`0x53FCC000`); the machine raises that
  input line 50 ms after reset (`patch_gpio.py`) so the boot check passes.

### DSP path (CSPI1 @ 0x43FA4000)

* Images `binary/fxdsp_image_48k_2` (32256 B) and
  `binary/mixdsp_image_48k_2` (50776 B) are byte-streamed with bit-reversed
  bytes (LDR format); `dsp_boot` = 0x80129D8C, send = 0x8013541C.
* Handshake (0x8013551C): 6 words exchanged;
  TX `FEDCBA98 0009800C 00000002 00000000 00000000 00000000`,
  success requires RX word 4 == 0 and RX word 5 == 0x0000073E.
* `x32-dsp` stub (patch_dsp.py) implements the one-word-lag slave: it detects
  the full `FEDCBA98 0009800C 00000002 0 0 0` sequence, replies `0x73E` so
  RX word 5 matches, and returns zeros otherwise.
* Traffic analysis (X32_DSP_LOGTRAFFIC=1, tools/analyze_dsp_traffic.py):
  the two images are 12694 words (mixdsp, 50776 B) and 8064 words (fxdsp,
  32256 B); each is followed by exactly one handshake and then **no further
  SPI traffic**. Runtime DSP control/metering must go over another path
  (FPGA/parallel), so the stub is complete for boot purposes.
* LDR stream structure (documented format found):
  - the stream is the ADI SPI-slave boot format documented in EE-177
    ("SHARC SPI Slave Booting", Rev 3, applies to ADSP-2116x/2126x/2136x/
    **2137x**; retrieved via the Wayback Machine);
  - first 0x600 bytes = boot kernel (byte-identical between mixdsp and fxdsp);
  - from 0x600: initialization sections parsed by the kernel:
    `u32 tag, u32 count, u32 address` followed by `count` data words;
    the tag list (0x00 FINAL_INIT, 0x01..0x1A ZERO_*/INIT_* for DM16/32/40,
    PM16/32/40/48, DM/PM64, PM*_EXT) is in EE-177 Listing 3;
  - per-tag data sizes (validated by fully parsing both stock images):
    INIT_DM16/PM16 -> count x 4 bytes; INIT_DM32/PM32 -> count x 6 bytes
    (sections always carry an even number of 48-bit words); ZERO_* carry no
    data; each section is 4-byte aligned;
  - the two 4.13 images parse end to end:
      mixdsp_image_48k_2: 909 sections
        (453 INIT_DM16, 454 ZERO_DM16, 1 INIT_DM32, 1 FINAL_INIT)
      fxdsp_image_48k_2: 70 sections
        (32 INIT_DM16, 33 ZERO_DM16, 3 INIT_DM32, 1 ZERO_DM32, 1 FINAL_INIT)
    both end with FINAL_INIT. CORRECTED: the bytes after the FINAL_INIT
    header (0x600 = 256 instructions, previously called a "trailing
    block") are the FINAL_INIT payload: the user IVT + startup stubs that
    overwrite the kernel area 0x90000-0x900FF at the end of boot. Unused
    vectors are `JUMP (PC,0)` traps; the reset vector (0x90004/0x90005)
    jumps to main (mix 0x90263, fx 0x900A8). The kernel itself is words
    0x05-0x91 of the first 0x600 bytes.
  - tag numbering is width based (EE-177's VDSP 4.5 names do not apply):
    0x01 ZERO16, 0x02 ZERO32 (no data), 0x04 INIT32 (count x 4-byte words),
    0x05 INIT48 (count x 6-byte SHARC instructions).
  - the 0x05 sections are SHARC program code stored as **plain
    little-endian 48-bit words**. RETRACTION: an earlier note claimed bytes
    2/3 were swapped; that was wrong (the validation tests - branch targets
    in a wide window, DO counts assumed at bits 23-16 - were too weak to
    distinguish). Plain LE is confirmed by: (1) all 31 Type 8 *direct*
    (absolute) targets in mix land inside the loaded code 0x90100-0x90891;
    (2) Type 12a decodes exactly per the PRM as DATA(39-24)/RELADDR(23-0)
    (first delay loop = 0x1388 = 5000 iterations); (3) T14/T17 addresses
    such as 0x00099D86 fall in the real DM regions; (4) 100% of compute
    words in the stock mix/fx images AND OpenX32's compiler-generated
    dsp1.ldr decode to documented PRM chapter-12 opcodes. The earlier
    "undocumented opcode"/"CU=3" residue and the move-only/short-compute
    heuristics were artifacts of the swap and have been removed.
    Type 8: sub 0x06 = absolute ADDR, 0x07 = PC-relative; B (bit 39) = call.
  - using the ADSP-21160 Instruction Set Reference opcode map (Table 2-14):
    type = bits 47-45, and for 000xxx - bits 44-40; implemented in
    `sharc_instruction_class()`.
  - program load map from `x32emu dsp-inspect`:
      mixdsp: 1 INIT48 section  (1938 instructions @ 0x00090100)
      fxdsp:  3 INIT48 sections (820 @ 0x90100, 2661 @ 0x90438, 290 @ 0xE0000)
    the 0x04 INIT32 sections are the parameter/coefficient tables.
  - the 2136x HRM confirms internal RAM starts at normal-word address
    0x00080000 (IVT there when SYSCTL.IIVT=1) with four blocks configurable
    as 32/48-bit wide via SYSCTL.IMDW0-3.
  - `x32emu dsp-image` materializes the memory map the kernel would leave:
    every non-final section loads `count` consecutive normal-word addresses
    (`address` advances by `count` regardless of tag - verified on 903/908
    consecutive pairs in mix); INIT48 sections store 6 bytes per word,
    INIT32 4 bytes, ZERO tags no payload. Region layout (words):
      mixdsp: 0x90100 code 1937 | 0x99140 3401 | 0xB8000 6909
              | 0xC0000 8076 | 0xE0000 7811
      fxdsp:  0x90100 code 820 + 0x90438 code 2661 + ZERO32 | 0x99800 2001
              | 0xB8000 7664 | 0xC0000 7966 | 0xE0000 code 290 | 0xE0240 7409
    Odd-count INIT48 sections carry one zero pad word (12-byte alignment,
    header count=1937 vs 1938 stored); the pad is not loaded.
    `--out FILE` writes an X32DSPIM container (magic, version, segment list:
    u32 address/count/word_bytes/data_size + decoded little-endian data).
  - next for the SHARC core: emulate the ADSP-2137x core (reset via the
    x32-dsp stub), load the X32DSPIM image, start at the kernel entry.
* `x32emu dsp-inspect <update>` (`src/ldr/dsp_ldr.*`) prints the section map
  of both DSP boot streams (`--all` for the full listing);
  `x32emu dsp-disasm <update> [--all]` lists decoded INIT48 words with
  instruction class, direct-branch targets and DO-loop bounds;
  `x32emu dsp-image <update> [--out FILE]` builds the loadable memory image
  (X32DSPIM) for the future SHARC core.
* `x32emu dsp-run <update> [--member PATH] [--entry ADDR] [--steps N]
  [--trace] [--regs]` (`src/dsp/sharc_core.*`) is the SHARC core skeleton:
  48-bit PM / 32-bit DM (1M words each + sparse external banks for the
  0x03000024-class SDRAM accesses), full register file, PC/loop stacks.
  Implemented so far: Type 17 (immediate->ureg, UREG = bits 38-32),
  Type 14 (ureg<->DM/PM direct; G/D/L bits 41/40/39, 32-bit address),
  Type 18 (system-register bit ops; BOP = bits 39-36, SREG = bits 35-32,
  system codes share the UREG group-7 table), Type 12a DO-until (count =
  bits 31-16, RELADDR = signed bits 15-0 relative to the DO address),
  NOP/IDLE, return, and a best-effort Type 8 jump/call.
  UPDATED: the DSP is the **ADSP-21371** (identified from OpenX32 sources);
  the authoritative ISA is `analysis/prm.pdf` (ADSP-2136x/2137x/214xx
  Programming Reference). Compute field per PRM ch.12:
  CU(22-20) | OPCODE(19-12) | Rn(11-8) | Rx(7-4) | Ry(3-0), CU 000=ALU
  (op high bit = float), 001=Multiplier, 010=Shifter; dual-ALU = CU0
  op 0x70/0xF0; MUL/ALU = CU 10x/11x. Now implemented: fixed+float ALU
  (add/sub/avg/COMP/PASS/neg/ABS/AND/OR/XOR/NOT/MIN/MAX/FIX/FLOAT), the
  multiplier patterns (01/10/11yx f00r + SAT/RND/MR=0, 64-bit MR), shifter
  ops (LSHIFT/ASHIFT/ROT/OR-variants/BSET/BCLR/BTGL/BTST/EXP/LEFTZ/LEFTO),
  Type 6 immediate shift (0|OP6(21-16)|DATA(15-8)|Rn(7-4)|Rx(3-0)),
  Type 1 dual DM/PM(Ix,My) moves with post-modify, Type 3a conditional
  access+compute (UREG bits 29-23), Type 14/17/18, DO-until, NOP/IDLE,
  return, T8. The mix image's init routines run to completion; the 0x90300
  MAC loop executes nested do-loops with moves, COMP/EXP/BSET and
  `R0 = MRF + Rx*Ry` (400+ steps, zero unsupported). Open items:
  (a) shifter opcode values also appear with CU=000 in the stock images
  (opcode-union dispatch used; CU meaning on this core revision to review),
  (b) opcodes 0x0C/0x28/0x2C/0x60/0x68 unmapped,
  (c) multifunction (CU 4-7) not implemented,
  (d) condition-code numbering and T8 J/C/I semantics still best-effort.

### Display / panel mirror

The GUI uses an 8-bit indexed framebuffer and programs the i.MX25 LCDC
palette at 0x53FBC800. Earlier claims that LCDC was untouched and the
framebuffer was RGB565 were incorrect. The display driver keeps its state in
a struct at 0x801FC880:

```
+0x00 void   *heap buffer   (0x81C56CC4 at runtime)
+0x04 uint32 panel info     (0x01E00320 = height 480 << 16 | width 800)
+0x08 uint32 flags          (0x04000000)
+0x0C uint32 fb0            (virtual 0x8BF00000 -> physical 0x83F00000)
+0x10 uint32 fb1            (virtual 0x8BE00000 -> physical 0x83E00000)
```

The GUI renders into physical **0x83F00000**: 8-bit palette indices,
**1024-byte line stride, 800x480 visible**, drawn in
full. The CPU accesses it through the 0x88000000-relative alias; the
firmware literals use the 0x80000000-relative physical address.

`x32_panel` (patch_panel.py) mirrors that buffer into a QEMU display console
on a 100 ms timer, so the running GUI is observable headless:

```
qemu ... -display none -monitor tcp:127.0.0.1:PORT ...
# after boot:
screendump panel.ppm          # HMP, relative filename!
python tools/ppm2png.py panel.ppm panel.png
```

Geometry is exposed as device properties (`fb-base`, `width`, `height`,
`stride`). The panel device now captures LCDC registers at 0x53FBC000,
including the firmware-written 256-entry palette at offset 0x800. Each
palette word packs B:G:R as three 6-bit components, expanded to 8-bit RGB
for the QEMU display. Framebuffer base and stride writes update scanout.
Full LCDC timing/interrupts and overlays are not yet modeled.

Verified fresh capture: `run4/graphics_fixed.png`, 800x480, correct aspect
ratio and firmware palette (gray backgrounds, white text, yellow accents,
red/green meters). The old RGB565 mirror consumed two indexed pixels as
one color, causing both horizontal compression and cyan/blue artifacts.

Live viewing (QEMU is built with VNC enabled):

```
sh tools/run_gui.sh                 # WSL, starts the console
# then connect any VNC viewer on Windows to localhost:5900
```

Headless capture still works on the same run:

```
python3 tools/hmp_wsl.py 4590 "screendump gui.ppm"
python tools/ppm2png.py run4/gui.ppm run4/gui.png
```

Known cosmetic issue: `Restoring console status FAILED` appears because
`prefs/_nohg_special.init` is not part of the update package (factory data);
boot continues normally. (With `-nic user` present it reports `ok`.)

### Networking and OSC control (interactive)

The firmware's `mx25/fec.cpp` + `ip/ip_udp.cpp` + `app/commlink.cpp` bring up
the FEC with the emulated PHY. With QEMU user networking the guest obtains
10.0.2.15 (DHCP) and the OSC server on UDP 10023 is reachable via hostfwd:

```
-nic user,hostfwd=udp::10023-:10023
```

Verified end-to-end (tools/run_osc_control.sh):

```
/xinfo  -> 10.0.2.15, X32-00-00-00, X32, 4.13
/info   -> V2.07, osc-server, X32, 4.13
/ch/01/config/name "EMU TEST"  -> GUI shows EMU TEST
/ch/01/mix/fader 0.75          -> reads back 0.7498
```

So the emulated console is fully remote-controllable (X32-Edit/OSC) with the
GUI updating live on the VNC panel. `lan9118_phy_write: reg 18 not
implemented` is the only PHY gap seen; I2C slave-mode warnings come from the
device probe and are harmless.

The OSC command table (dispatch jump table at 0x8015B0E8) is:
`/xinfo /info /status /xremote /xremotefb /subscribe /unsubscribe /renew
/batchsubscribe /formatsubscribe /showdump /preference`. Subscription push is
verified (tools/osc_sub_test.py):

```
/subscribe ,si  /ch/02/mix/fader  1
/ch/02/mix/fader ,f 0.25   ->  console pushes
/ch/02/mix/fader ,f 0.24927  (repeatedly, ~1-15 Hz)
```

Meter streams (`/meters/N`) are produced by the audio engine; with the DSPs
stubbed the values are silent, so this is not usefully testable yet.

### Meter subscription command form (2026-11-18, supersedes the note above)

`/meters` takes a **string** argument naming the meter node — not an integer
and not a `/subscribe` node.  The handler at `0x800e381c` collects up to 64
string arguments and compares them against the `/meters/` prefix literal at
`0x8015afb8` (xref at `0x800e3948`, `ldr r1,[pc,#0x108]`).  Working sequence:

```
/xremote
/meters "/meters/1"          # OSC type tag: ,s
```

The console then streams `/meters/1 ,b <blob>` packets (408 bytes, ~10/s).
Verified by `tools/osc_meter_regress.py` (51 packets in 5 s) on the live
firmware with the patched QEMU.  Earlier probes with `/meters 1` or
`/subscribe /meters/1 1` produced nothing, which caused the wrong initial
conclusion that the meter path was dead.

Parameter tree coverage (verified by `tools/osc_scan.py` /
`tools/osc_addr_check.py`):

```
/ch/01/mix/{fader,on}  /ch/01/config/{name,color}  /ch/01/eq/1/g
/ch/01/gate/thr  /ch/01/dyn/thr  /ch/01/preamp/trim  /ch/01/eq/1/f
/bus/01/mix/fader  /bus/01/config/name  /mtx/01/mix/fader
/main/{st,m}/mix/fader  /dca/1/config/name  /fx/1/type  /fx/1/par/01..16
/config/mute/1  /config/solo/level
```

Note: bus/matrix indices are two digits (`/bus/01/...`); single-digit forms
do not resolve. `/aux/01/...` did not resolve (prefix may differ).
`/save` and `/load` exist and reply (`/save ,si 0 0`) but the scene-storage
semantics are not yet confirmed; channel-name changes DO persist across
reboots (verified with `tools/run_persist_test.sh`, 90 s run): the firmware
auto-saves console state to the userfs on SD and restores it on boot.

### Debug switches (bring-up only)

| Env var | Effect |
|---|---|
| `X32_ESDHC_DEBUG` | log eSDHC commands/data |
| `X32_CSPI_DEBUG` | log CSPI transmit bytes |
| `X32_CSPI_RX0` | return zero responses on childless CSPI buses (probe aid) |
| `X32_FPGA_DEBUG` | log FPGA slave transfers |
| `X32_DSP_DEBUG` | log DSP stub handshake events |
| `X32_DSP_LOGTRAFFIC` | log DSP words (first 40000) for traffic analysis |

## SHARC SPORT/DMA model (ADSP-2137x HWR rev2.2, archive.org manuallib 2700723)

- IOP writes (DM < 0x80000) hook SharcCore::iop_write. SPORT pairs at
  0xC00 (0/1), 0x400 (2/3), 0x800 (4/5), 0x4800 (6/7); DMA params at
  base+0x40+(n&1)*8+ch*4 = II, IM, C, CP. CP bit19 = PCI; CP points at the
  TCB's top word (II), with IM, C, CP below it. Addresses are 19-bit, internal = |0x80000.
- TDM: even SPORT = TX, odd = RX; words/frame = popcount(MTxCS/MRxCS).
- Default routing: SP0I->P6I(17), SP1I->P3I, SP2I->P7I, SP3I->P4I,
  SP4I->P8I, SP5I->P5I, SP6I->P16I, SP7I->P11I; P9I = EP0I, P1I = SPII.
- Mix: all 16 channels ping-pong 64-word blocks (8 slots x 8 samples) in
  0xB8000-0xB87FF, TCBs 0xB8807..0xB88FF; SP0A chain has PCI -> P6I.
  Fx: SP0-3 64-word, SP5/6/7A 16-word blocks in 0xC0000.., SP0A PCI.
- dsp-run --sample-steps 5541 (266 MHz/48 kHz) runs both images
  interrupt-driven from DMA in real time (no overruns, 0 unsupported).
  --rx-tone feeds a sine to RX slots: TX output currently all zero
  (initial observation; subsequent interpreter fixes expose nonzero Mix TX,
  but audio fidelity and host parameter delivery remain unverified).

### Type 5 source field correction and sustained FX interrupts

The previous Type 5a source layout was incorrect. PRM chapter 10's diagram
places SRC HIGH at bits 42-38 and SRC LOW at 32-31: `(HIGH << 2) | LOW`.
The former `(bits41-38 << 3) | bits32-30` misdecoded status-register moves.
In particular, FX instruction `773eb9000000` at 0x90277 moves USTAT2 to
MODE1, restoring the saved mode. The old decoder returned zero from a
reserved register and disabled interrupts after the first block. Likewise,
`77be00000000` and `77be80800000` read STKYx and STKYy, not USTAT1/MODE1.

After correction, standalone 60-million-step tone runs at 5541 instructions
per sample service all generated SPORT interrupts: Mix 1305/1305, FX
1258/1258, with zero unsupported instructions. This proves sustained
interrupt servicing, not cycle accuracy or correct audio. Mix transmits
nonzero words, including suspicious full-scale values; FX remains silent.
Mix SPORT1B completes only one block and needs investigation. SIMD register
banking, peripheral completeness and physical memory aliasing also need
validation before claiming audio fidelity.

`sh tools/dsp_sport_regress.sh` builds the executable and checks both real
images over eight million instructions, requiring at least 20 interrupts,
all P6I block interrupts serviced, no early stop and no unsupported opcode.

### ARM-to-DSP runtime path: dormant (root cause localized, 2026-10-07)

OpenX32's `dsp_spi.c` defines a `*`/`#` parameter protocol, but the STOCK
firmware shows no such traffic: after both LDR boots + handshakes, CSPI1
carries exactly ONE word (`0x80`) and then silence — even while OSC
fader/mute/EQ/bus/FX/scene-save/scene-load changes are applied and
confirmed via read-back (`tools/run_dsp_osc.sh`, `run_dsp_wide.sh`,
`run_dsp_variety.sh`, `run_dsp_meter.sh`; meter subscriptions also yield
zero messages). `analyze_dsp_traffic.py` reports identical word counts
(20771) with and without parameter activity.

ARM-side reverse engineering (all verified by execution, not assumed):
- Runtime DSP driver exists: command queue (`0x8012B58C`, entries queued
  from node-sync methods at `0x80036F2C`/`0x80037660`), flush
  (`0x80135720`, float math + table build), sender (`0x801356AC`,
  writes CSPI1 `0x43FA4000` CTRL=`0x01F00073` then transfers).
- Boot send (`0x8013541C`) / handshake (`0x8013551C`, validates 5th
  response word == 0 and 6th == `0x73E`) run before t≈5s and pass against
  the stub honestly (zeros are what a real stock DSP returns: its TXSPI
  is never written since the 0x90850 routine never runs).
- GDB breakpoints are PROVEN working (`tools/rsp_bptest2.py`: BP-WORKS on
  the idle loop). With 9 breakpoints across queue/flush/sender/callers,
  ZERO hits occur over 100s+ of confirmed OSC activity
  (`tools/run_dsp_wide.sh`, `run_dsp_variety.sh`).
- DSP-side flag RAM `0x801A8F08` reads `1` (send due) with zero writes
  over 80s of OSC activity (write-watchpoint via `tools/rsp_watch.py`,
  `tools/run_dsp_watch.sh`).
- DSP-side SPI slave handler (`0x90850`, RXSPI drain + TXSPI responses)
  has NO caller: no direct/indirect branch targets it, it is skipped by
  the per-block flow (`0x9084E` always jumps back to poll), the P1I
  vector is a bare RTI, and `--spi-log` shows zero RXSPI/TXSPI touches
  over 30M steps. SPICTL is programmed `0x4F04` (slave, 32-bit,
  MSB-first, mode 3, TIMOD=00 core RX) with a 128-word circular buffer
  at `0xC0000` — all configured, never consumed.

Conclusion: the node→DSP-sync trigger never fires, so the DSPs run
autonomously on boot-loaded defaults. GDB use is safe ONLY when attached
after boot (`tools/rsp_bpn.py`, `rsp_bptest*.py`); attaching during early
boot appeared to stall once (not reproduced — likely coincidental
boot flakiness, also seen without GDB). Windows Python cannot reach fresh
WSL ports; all guest scripting must run inside WSL.

Do NOT "fix" this by faking stub responses or driving DSP gains from the
host: the zeros are faithful, and the trigger hunt (node-sync methods'
callers / DSP-ready gating) is the real next step.

### Mix default-patch TX baseline (measured, `--tx-cap` + `--rx-slot`)

With the ARM chain dormant, the Mix DSP runs its default patch. Measured
with `--rx-tone --rx-freq F --rx-slot 0` (0.25 FS sine on RX position 0)
and `--tx-cap` PCM capture (`tools/../analysis/audio_probe.py`):
- SP4A burst-3 carries a 16:1-decimated (3 kHz) UNITY copy of input ch0:
  100 Hz in -> 30 distinct phases, peak 0.2499 FS (-0.003 dB);
  1000 Hz in -> 3 phases (alias-consistent); 4000 Hz in -> 2 phases,
  peak 0.2165 FS (alias-consistent); silence in -> all zeros.
  Nonzeros occur exactly 1 per 16 frames starting 16 frames after DMA
  start (one word per buf2-block). Slowing the audio clock 4x
  (`--sample-steps 20000`) reproduces the identical pattern, so it is
  genuine firmware behavior, not a CPU/DMA race artifact.
- SP4A/SP6A burst-1 is a constant `0x80000000` with and without input
  (static marker, not audio). Even burst positions are pure zeros.
- SP0/SP2 TX (local-audio candidates) are completely silent; FX TX is
  silent everywhere.
- CPU writes only the SECOND ping-pong half of TX buffers every block
  (e.g. `0xB8400-0xB85FF`); first halves (`0xB8600-0xB87FF`) see no CPU
  accesses. External-port DMA (programmed every other block via
  DMAC0/CPEP0=`0x38909`) is NOT modeled, so P9I never fires; whether
  buf1 halves are EPDMA-fed on real hardware is unconfirmed.

Inference (needs FPGA-side confirmation): SP4A looks like a multiplexed
uplink — muted audio on even positions, sync marker + decimated
measurement/sidechain on odd positions — rather than the main mix bus.
Local-audio proof awaits host parameters (blocked on the dormant chain
above), NOT on more DSP core work.

### Mix SPORT1B is parked by the firmware, not stalled by the model

The earlier "SP1B completes only one block" observation is firmware
behavior. Tracing CP writes shows the firmware writes a nonzero chain
pointer to every SPORT once at startup (frame ~381), then writes zero to
CPSP1B every 16 frames. Only SP1B ever receives these zero writes, so the
firmware intentionally parks that channel after its two ping-pong buffers
deliver (blocks settle at SP1B=2 while all other Mix channels continue).

The peripheral model now latches the CP link on write per the hardware
reference (zero disables chaining after the current block finishes, nonzero
performs chain insertion) instead of aborting the in-flight block
immediately. The parked SP1B end-of-chain raises the masked SP1 interrupt
(IRPTL bit 14 stays pending, correctly never taken). The regression check
pins this behavior: P6I count must equal SP0A blocks, and Mix must show
exactly SP1B=2.

## 2026-10-08: Real ARM->DSP parameter path (supersedes "dormant" above)

### RETRACTIONS (evidence-based; earlier conclusions were emulator bugs)
1. "ARM-to-DSP runtime path dormant / node-sync trigger never fires" -- WRONG.
   Root cause was QEMU, not firmware: the CSPI model never raised its IRQ,
   and QEMU's i.MX25 AVIC cleared level-held sources on vector reads.
2. "Mix SPORT1B intentionally parks after 2 blocks" -- WRONG. The periodic
   CPSP1B=0 writes came from a filter loop (PM(I8,M14)<=R10 @0x907B6)
   whose pointer went wild because Type 18 BOP was decoded as a 4-bit
   field (BIT CLR executed as TGL). Proven by rebuilding the old core and
   tracing (`tools/oldcore_c4f.sh`). Regression now requires all channels
   to keep pace with SP0A.
3. "SP4A carries a 16:1-decimated unity copy of input ch0" (and the whole
   default-patch TX baseline) -- WRONG. The SPORT model assumed even=TX /
   odd=RX in multichannel mode; on the ADSP-2137x every SPORT is
   independent and direction is SPTRAN (HWR ch.7). Mix: SPORT0-3 RX,
   SPORT4-7 TX (dumped from the booted firmware, `dsp-replay --dump-sports`).

### ARM side (verified by disassembly + execution)
- CSPI1 runtime traffic is a FIQ-driven streaming engine in low RAM:
  FIQ vector 0x8000001C -> 0x800000D0 -> state pointer @0x80000220.
  State A 0x800000D4 drains RX, takes descriptor {buf,hdr,count,conreg}
  from a ring (0x80000228), sends FEDCBA98,hdr,count (+1 for reads);
  TX state 0x80000144 pushes <=8 words/interrupt (escapes magic);
  RX state 0x800001A0/0x800001E8 clocks dummies, stores replies (meters).
  Driven ONLY by the CSPI transfer-complete interrupt (INTREG TCEN),
  AVIC IRQ 14 typed as FIQ (0x8013BA14/0x8013BB04 configure the AVIC).
- Wire protocol: hdr bit30=1 write / 0 read, bits19-0 = DSP address.
  `tools/decode_dsp_stream.py`. CS0 = Mix, CS1 = FX.
- The boot "handshake" FEDCBA98 0009800C 2 0 0 0 is a protocol READ of
  2 words at 0x9800C (32-bit alias of the IVT); 6th reply must be 0x73E.

### QEMU fixes
- `fsl_cspi.c`: real CONREG/INTREG/STATREG semantics, 8-deep TX/RX FIFOs,
  XCH and SMC starts, one word per word-time (DATARATE/BURST_LENGTH from
  CONREG, ipg 66.5 MHz) so the FIFO paces the firmware, TC/RR/RO status,
  IRQ = STAT & INTREG. `X32_CSPI_REC=file` records "t_ns cs word reply".
- `patch_avic.py`: NIVECSR/FIVECSR reads no longer clear level sources.
Result: continuous runtime stream (5.36M words / 65 s; Mix 4.1M, FX 1.2M).

### DSP side: real SPI-slave boot (`dsp-run --spi-boot`)
Boot-ROM reset state (SPICTL 0x4D22, SPIDMAC 7, IISPI 0x98000, CSPI 0x180,
P1I unmasked, IDLE at 0x90004), raw LDR clocked at the ARM's real CSPI1
rate (DATARATE 4 -> 1.04 MHz -> ~8190 SHARC cycles/word). Wire word =
bitrev32(file LE word) (12694/12694 match vs captured traffic).
Kernel final-init mechanism (now executed, not modeled ad hoc):
FINAL header count/addr fields carry the user's real P1I instruction
(Mix JUMP 0x9084F, FX JUMP 0x90E75) -> PX = PM(0x90003) via the 32-bit
alias; SYSCTL IMDW0 set; DO UNTIL EQ loop retargeted by PCSTK=0x90003;
IDLE in a delay slot; final DMA overwrites the IVT; user reset word
`DM(I4,M5)=R9; PM(I12,M13)=R11` installs PM(0,I8)=PX at 0x90004 (48-bit
via IMDW0) while clearing SYSCTL; the loop's pipelined termination test
re-executes 0x90004 -> P1I = JUMP to the SPI ISR.
`tools/dsp_spiboot_regress.sh`: both images PASS (P1I correct, verify
reply 0x0000073E produced by the firmware's own ISR).

ISA/peripheral fixes this round (each PRM/HWR-sourced): Type 18 BOP 3-bit;
ALU AZ/AN/AC/AV for all fixed ops, float AZ/AN/AV, multiplier MN/MV; FIX
rounds per MODE1.TRUNC with saturation; PX/PX1/PX2; T15 G=1 uses DAG2;
secondary register files (SRRFL/H, SRD1L/H, SRD2L/H) incl. via BIT ops;
Type 13 DO UNTIL; DO loops push/pop the PC stack (PCSTK retargets);
arithmetic-loop termination at e-4 with pipeline-bubble rule (matches
PRM short-loop examples); Type 20 push/pop/flush; IDLE resumes after
RTI incl. inside delay slots; byte-aliased internal RAM for all 4 blocks
(48-bit at 6(n-B), 32-bit at 4(m-B)); SYSCTL IMDW0-3 latched per
instruction; SPI slave with DMA (SPIDMAC/IISPI/IMSPI/CSPI/CPSPI, PCI) and
MSBF bit order; SPORT direction from SPTRAN.

### Parameter-to-DSP proof (fader), record/replay
`tools/run_rec_fader.sh` records the real ARM stream while OSC moves CH1
fader 0.75 -> 0.375. `analysis/rec_diff.py`: ARM writes Mix DM 0xC088E
0.998875 -> 0.0994389 (= X32 law 80f-50 dB, bit-exact). `x32emu
dsp-replay rec.txt 0 --mark-ms T` boots the core from the RECORDED boot
stream, applies every value-changing write frame through the DSP's own
SPI ISR at 16.6 MHz word spacing (read frames + identical rewrites
skipped, idle gaps compressed: documented replay caveat), sine on all RX
slots, RMS per TX slot. Verified:
- DSP memory DM[0xC088E]: 0.998875 (W1) -> 0.0994389 (W2), written by the
  firmware's ISR; read every block by 0x9074E (gain smoother).
- DSP working gain DM[0xE0ED3]: 0.99887 -> 0.09999 (smoothed toward the
  new target) -- the ARM fader changes the DSP's audio math.
BLOCKER for PCM proof: the smoother runs in SIMD (BIT SET MODE1 PEYEN|
BDCST1 @0x90747); the PEy lane is not implemented, so odd-index gains
(e.g. DM[0xE0ED2]) stay 0 and the faded channel never reaches a TX slot.
Next: implement SIMD (PEx/PEy compute, dual-lane memory moves at I and
I+1, broadcast loads, ASTATy/STKYy, complementary registers).

### SIMD (PEx/PEy) implemented -- 2026-10-08
MODE1.PEYEN executes every compute on both PEs via a lane swap (R<->S,
ASTATx<->ASTATy, STKYx<->STKYy, MRF<->MSF); per-lane conditions; dreg
moves (T1/T3/T4/T6a/T14) move the complement at address+1, broadcast
loads (BDCST1 for I1, BDCST9 for I9) use the same address; one DAG
post-modify; T5 complements dreg->dreg moves; T17 loads both. Also fixed:
Type 2/6b now honor COND (bits 37-33; were always executed); multiplier
RND family (0x18-0x1F). Evidence: the Mix gain smoother's PEy lane now
updates odd gains (DM[0xE0ED2] 0 -> 1.2589, tracking DM[0xC088D]); all
regressions pass with zero unsupported instructions.

### Audio output status (NOT yet validated)
With correct SPORT directions + SIMD, Mix TX SPORT4/6 carry signal, but no
output follows the CH1 fader, and a 64-tone routing probe (`dsp-replay
--multitone`, input k = 200(k+1) Hz) shows harmonic-series spectra (e.g.
SP4B slot3: 800 Hz at -3.9 dBFS plus odd harmonics) -- not linear mixing.
SP6 slots are input-independent full-scale constants (markers).
Open hypotheses, to test next: (1) TDM sample format the firmware expects
(24-bit left-justified vs full 32-bit) and its FLOAT/FIX scaling;
(2) remaining numeric gaps (40-bit extended float, MRF/MRB modeled as one
accumulator, SAT/flags of multiplier); (3) which TX slot is the post-
fader main bus (FPGA routing unknown); (4) internally generated signals.

## 2026-10-10: CH1 path traced end-to-end; TX silence is console routing
state, not an emulator bug (retracts the four hypotheses above)

`--trace-range` (now with R0-R15), `--wtrace LO,HI,N` (+`--wtrace-reads`,
storage-level incl. DMA/alias/ping-pong), `--peek/--peek-rms` (W1+W2),
`--dump-pm`, repeatable `--dump-mem`, BTF/TST counters. Scripts:
`analysis/{decode_rec,dump_params,ch_entries,diff_tables,table_times,
sweep_analyze,rd_replies,goertzel,fanout_map}.py`,
`analysis/{wtrace,wt_bus,wt_links,rms_fader,rms_long,rms_wide,map_slots,
val_dist,link_w}.*`, `tools/{run_rec_routed,run_rec_sweep,osc_route,
osc_sweep,osc_query,dsp_fader_regress}.sh`, recordings
`run4/rec_routed.txt`, `run4/rec_sweep.txt`.

### Signal path (CH1, rx-only SP0A slot0, all values evidence-backed)
RX `0xB8000` (tone OK) -> input fan-out `0x90305` -> float buffers
`0x99150+` -> strip input `0xC0E54` (0.29) -> strip/EQ+gain loop
`0x90376` (uses CH1 working gain `0xE0ED3`) -> post-strip `0x999E2/999E4`
(0.31). Fader control proven settled: target `0xC088E`
0.998875->0.0994389, working `0xE0ED3` 0.99887->0.099439 (settle 0.5 s).
`--peek-rms` W1 vs W2 (settled, multitone and single-slot): every
internal buffer bit-identical (999e2/999e4 0.314603/0.314603, c0e54,
99252, 99152) -- the fader changes NO audio PCM in steady state.
TX: only raw stride-8 passthrough `0x9073D` (SP4A slots 2/4/6, ignores
fader) and -1.0-DC constants (SP6A, muted slots); SP5A/SP7 silent.

### Why (all verified, no emulator bug found)
- Fader tap `0x9038D` (`F8=F2*F4`, F4=`0xE0ED3`) multiplies states at
  `0x99252+`, which the fan-out fills with zeros (undriven-slot copies);
  the live input (`0xC0E54`) bypasses the tap into pre-gain `0x999E2`.
- Channel outputs target shared scratch/nulls (`0x99CCC/0x99CDB`, last
  writer = silent ch16 wins); Main buses `0xC19C4/0xC1A14` have NO
  writers except boot zero-fill (full-run `--wtrace` proof).
- TX converters BTF-skip every bus read (`0x90713`, cond 13 = TF verified
  against PRM Table 10-4 opcode 01101); BTF is near-permanently false
  (67.6M TSTs, only ~8k flips, final 0) because output-enable masks are 0.
- ARM tables are byte-identical with/without ST-assign/mute/master OSC
  (`analysis/diff_tables.py` rec_fader vs rec_routed): ST/on/master set
  commands are no-op dups (fresh-boot defaults already ST=1/ON=1); they
  touch only c088c param words, never pointer tables. Tables refresh
  0-55.8 s post-handshake, then freeze; params refresh continuously.
- Fresh-boot OSC defaults: ST=1, ch ON, master DOWN (0.0), ch faders
  mixed; DSP meter replies are QEMU-stub zeros (useless).
- Retracted: TDM-format, 40-bit/MRF numeric, I7-overrun, 903E3-divergence
  (fixed-vs-float misread: 0xE0AEC2A1 = -0.24 fixed, valid), BTF-stuck
  (faithful), "99CCC audio path" (metering/null sink).

### Verdict
The recorded console is in a blank/unrouted state (blank SD image ->
factory defaults route nothing to Main); the emulator reproduces it
faithfully (every mechanism checked against PRM/HWR with sane values;
zero unsupported). Fader->TX PCM is unachievable in this state by
construction. What is needed: a routed scene (SD) or routing controls
that actually rewrite DSP tables (ST/on/master/mono/mlevel/bus do not;
output-patch/mute-group OSC nodes unknown). See `tools/dsp_fader_regress.sh`
(EXPECTED_DB_W1W2_999E2 flips 0.0 -> -20.05 once routing exists).

## 2026-10-10 (pm): option 1 exhausted, option 2 advanced -- routing
controls hunt + ARM table-builder RE

New recordings: `run4/rec_sweep.txt` (ST/on/mono/master/ch-fader/ch2-ST
flips), `rec_sweep2.txt` (bus/DCA/matrix/sends/mono-master),
`rec_sweep3.txt` (source/mute-group/DCA/bus-on/mono-on/send-on),
`rec_sweep4.txt` (bus/matrix ST). Tools: `osc_discover/brute/sweep*.py`,
`run_rec_sweep*.sh`, `sweep_{analyze,diff,tables}.py`, `bus_ab.sh`,
`sweep_marks.sh`, `table_times.py`, `hs_time.py`, `rd_replies.py`,
`ch_entries.py`, `diff_tables.py`, `arm_{dis,callers,xrefs}.py`.

### Command -> DSP-word map (all verified by version diffs)
- CH1 ST: +0x82/83 (1.0/0.0); CH2 ST: +0x84/85. Mute zeroes fader word.
- Main master gain: +0x4FA/FB (0.3148 @0.5, 0.9989 @0.75). Bus 1-4
  masters: +0x44A-D. Matrix 1: +0x516. Main-mono: +0x4FC/FD.
- Source-select drives the e0e32 strip input pointer (+0x00):
  src1 -> 0x99152, src0(off) -> 0x99CDC, src2 -> 0x99153. Nothing else
  in the table moves.
- POINTER TABLES (e0aa2/e0b45/e0d39/e0e32/...) are init-static (one
  version each, refreshed identically); only c088c params version with
  commands. Bus A/B test (masters UP vs DOWN): buses/TX unchanged.
- Brute-forced 147 OSC nodes: NO output-patch/scene/send-level/mute-group
  nodes exist (all TIMEOUT). Only bus/matrix ST found new
  (`/bus/01/mix/st`, currently 0); setting it reaches DSP params but not
  tables or audio. Fresh-boot defaults: ST=1, ON=1, sends ON, master DOWN.

### ARM table builder (option 2, dcpapp.bin)
Frame descriptors at 0x8014B438 (16 rows; counts match observed frames
bit-exact). DSP-address lists at 0x8033FA4+ (99CDC/99152/...) referenced
by 32 ARM LDRs in 0x80034xxx/0x800356xx-0x80036exx. Per-channel builder
at 0x8003561C (single caller 0x800ECA38): stores template pointers into
ARM RAM (+0x7000 object) with CONDITIONAL nulling -- `TST r5,r8` (r5 =
([state+0x3C]!=0), r8 = OR of query fns 0x80148554/6C testing address
classes) zeroes the pointer unless both agree; buses/mains (r2>=0x10)
take direct (ungated) template pointers. So input-channel DSP pointers
are query-gated at build time from ARM state, then frozen; no OSC
touched them in any sweep. DSP meter replies in QEMU recs are stub
zeros (x32_dsp.c), unusable.

### Specific blocker (traces support it; no emulator bug behind it)
No available OSC control rewrites DSP routing tables (proven: 4 sweeps,
~40 commands, tables byte-static; only params version). Output-patch,
scene recall/load, and send-level OSC nodes do not exist on this
firmware (147-node probe). The ARM builder gates channel pointers on
internal state at init and freezes them. Hence CH1 cannot reach any
SPORT TX in any attainable console state. Unblocking needs a routed
scene on SD (sd_core.img is blank zeros) or console-UI routing.

### Scene/OSC routing verdict + replay fidelity (2026-10-10, mission work)
- Upstream research (pmaillot/X32-Behringer: X32SetScene/X32ds_node
  (`/node ,s <subtree>` aggregate interface); saddleback scene-format
  README (dB/ON-OFF scene syntax, `/outputs/main` numeric source IDs,
  `/config/routing/OUT` bank lists); real `Soundboard Setup.scn`
  inspected but not imported). Key correction:
  bus sends use `/ch/01/mix/NN/level` (float; `/ch/01/mix/NN` itself is the
  int on/off), output routing uses `/config/routing/OUT/1-4` (Xo14 lists)
  and `/outputs/main/NN/src|pos|invert`.
- Four routing sweeps (`rec_sweep[2-5].txt`): ST/on/mono/master/bus/DCA/
  matrix/sends/mlevel/source/bus-ST all reach DSP as c088c param versions
  (exact word map: ST +0x82, mute zeroes fader word, master +0x4FA,
  bus masters +0x44A-D); source-select is the ONLY control that moves a
  pointer table (e0e32+0x00: 99152->99CDC->99153). Pointer tables otherwise
  init-static; buses/Main silent in every state (bus A/B, bus-ST A/B).
- Factory `X32.init` (text OSC): everything DOWN (-144 dB), ST=ON, no
  groups; userfs scene area EMPTY (zeros); no `.scn` anywhere; `-show/*`
  OSC has no GET/SET handler; panel has no input model (display-only,
  surface MCUs n/a). No attainable routed scene exists.
- Replay fidelity proven bit-exact (`analysis/fidelity.py`): DSP
  c088c/e0aa2/e0e32 memories == rec payloads, 0 diffs. The ARM genuinely
  sends nulls; the emulator holds and processes them faithfully.
- Regression `tools/dsp_fader_regress.sh` passes deterministically
  (control slew + strip integrity + passthrough + boot + zero
  unsupported); `EXPECTED_DB_W1W2_999E2` flips to -20.05 on routing.

### Sweep6: sends move input pointers, buses still starve (2026-10-11)
`rec_sweep6.txt` (routing strings, output patch XLR15/16<-1/2, send
on/level/pan/type POST, ch+main, fader steps; all accepted with readbacks).
`e0b45` table moved twice (only non-init table movement besides source):
+0x00/+0x02 `c0e54->c0e84` under odd-send blocks — send-driven strip
input-pointer swaps. A/B across the change: `c0e54` 0.0995->0.2225,
`c0e84` live 0.238/0.183 (tone!), `999e2` flat 0.313/0.314, buses
(`c1044/c19c4`) zero, TX passthrough+DC. So sends redistribute live
input/state buffers but nothing fills buses or Main; converters still
BTF-skip. Odd sends carry pan/type (even-send subnodes TIMEOUT, correct
per scene format). Output-patch/src/pos accepted (FPGA-side, DSP-silent
as expected). `tools/osc_sweep6.py`, `run_rec_sweep6.sh`,
`sweep6_{tables,e0b45}.py`, `e0b45_ab.sh`, `wt_e0b45.sh`.

### DMA-phase / lane-balance audit: no emulator defect (2026-10-11)
Suspected R0-zero reads (fan-out `090310`, I8=slot0) of being a SIMD
lane-swap or DMA-phase bug. Audited: T1 lane swap/swap-back balanced
(`sharc_core.cpp` T1 + all `swap_lanes` sites paired); TCB layout verified
live (`sport_load_tcb`: `d.ii`=buffer, `im`=1, `c` counting, `cp`=pointer;
TCB RAM `0xB880C-F` = `[next, 64, 1, base]` as modeled); per-sport IRQs
(~11 taken/block) match firmware-unmasked vectors (8 sport invocations
per block, intended); RX `ii` advances normally. R0-zero is phase/timing
(some invocations read pre-fill words), identical on real hardware given
identical code and tables. No change made; temporary `[rx]` diagnostic
removed. TX silence remains fully explained by routing state.

### BTF/TST audit (supports "gates skip faithfully", 2026-10-10 pm)
Cond 13 = TF verified against PRM Table 10-4 (01101). Full-run BTF
counters: 67.6M TST execs (all boot-time spin-wait at 0x90039 polling
USTAT1.15 during LDR download; the vector is patched to IDLE after
boot), only 19 runtime sets (90855 x18, 9006b x1), final BTF=0. No
T18 SET/CLR of USTAT4 exists in 0x90000-0x908FF (`--dump-pm` proof), so
USTAT4.0 stays 0 and the TX-converter bus-read gates (0x90713 etc.)
correctly never take -- on real hardware too. An earlier "pm dump is
zeros" scare was a grep address-width bug (5- vs 6-digit); PM is live
(`090039:073e...` IDLE vector, `090376:2882...` strip). TST-site
attribution verified via `cur_pc = pc_now` per step.

### Payload writer hunt + methodology corrections (2026-10-12)
FIQ frame queue fully mapped live (`analysis/gdb_queuefull.py`): 58
entries s00-s57 @`0x801a8f0c`, all `0x40xxxxxx` WRITES (bit30=wr; the ARM
only pushes, never reads back). Payload ptrs (static heap, contiguous
`0x81D5ACD4+`, each used once — no VA aliasing): e0e32->`0x81D62258`,
e0d39->`0x81D61E44`, e0b45->`0x81D616C4`, c088c->`0x81D5D4DC`. Two CONREG
classes: `01f00073` (15 big tables) vs `01f01073` (small controls
c0f62/c0f73/c03f0/c0412-series). `rec_minimal.txt` cs split
(`analysis/cs_check.py`): cs0 1.7M words, cs1 505K (23%) — the small-
control class is cs1-bound (c03f0 x189 on cs1, zero on cs0), i.e. FX-DSP
traffic. Mix-side ARM traffic is ONLY the 15 full-table pushes; all
prior Mix-side conclusions (cs0-filtered) stand.
CRITICAL methodology gotchas found and covered: (1) GDB `?` PAUSES the
VM (QEMU quirk, proven running->paused); gdb `c` does not resume it —
HMP `cont` (4592) is mandatory after any `?` session. All GDB scripts
must avoid `?`; always HMP-cont last. (2) ELF mapping skew: live VA =
file_offset + `0x7FFFF000` (0x1000 skew vs assumed base; proven via
halt-code bytes + descriptor `000e1c65` at file 0x14C438). Prior
file-offset static analysis must add 0x1000; VA-side (GDB) work is
unaffected. (3) The "halted at 0x80140328 with pattern regs" scare was
a `?`-pause artifact: that pc is an AVIC-waiter thread (`0x801402B0`:
AVIC base `0x68000000`, NIVECSR/FIVECSR spin, WFI, flag set/clear at
`0x53F9C000`/`0x53F98000`); pattern regs are its untouched r4-r11.
Clean exec-BP reruns (VM verified running, flips verified landed via
payload polls): builder `0x8003561C`/`0x80035724` 0 hits across 3
source flips (`gdb_builder2.py`); node-sync `0x80036EDC`/`0x80037614`/
worker `0x800375A4` 0 hits across 3 flips (`gdb_nodewatch.py`). The
earlier builder-0-hit runs that sent `?` were contaminated and are
superseded by these. Corrected-mapping disassembly
(`analysis/dis_sync.py`): `0x80036EDC` dispatches via vtable then
queues through `0x8012B58C`; `0x80037614` queues plus a 0x44-byte
memcpy loop and per-index worker calls — real node-sync code, just not
on the source-select path. CPU-watchpoint evasion: 90 s armed Z2 on
`0x81D62258+0` while a flip landed (`99152->99CDC`, `gdb_watch3.py`)
with no hit — the payload writer bypasses CPU data watchpoints
(SDMA copy or shadow-buffer+queue-pointer-swing; open). Tools:
`gdb_{queue,queuefull,payload,rescan,mem,hunt,watch3,builder2,
nodewatch,health,flipback,flip,qonly,forensic}_.py`,
`sweep3_causal.py`, `mark_times.py`, `cs_check.py`, `elf_search.py`,
`dis_{halt,sync}.py`, `wt_e0e32_{run,sum}.sh`, `qbg.sh` (setsid
survives tool timeouts; plain `&` background procs do not).

### Bulk minimal scene: coherent routing still yields null outputs (2026-10-12)
`emulator/tools/run_rec_minimal.sh` -> `run4/rec_minimal.txt` (68 MB,
2.2 M lines): fresh boot, 13-line authentic scene via `/` bulk writes
(`analysis/minimal_routed.scn`, all accepted, `/node`-verified), then
fader 0.75->0.375 (-20 dB MARK). WR set identical (same 15 addrs — no
new control entries from a coherent scene). Only movements: e0e32+0x00
`99cdc->99152` (scene source=1) and c088c fader versions; e0d39
+0xA3-B2 (16x `99CDC`) and b9ae9 coef fills are boot-time (t=0.6 s),
scene-independent (`analysis/minimal_{tables,diff}.py`). DSP replay
(mark 53500, 1 kHz -12 dBFS): every TX slot delta +0.00 dB (SP4A
passthrough + DC/muted slots unchanged). A coherent authentic scene
does not build output routing either — the sparse-vs-bulk loophole is
closed and Phase-3's stop condition is met: no further configuration
experiments; the missing piece is the ARM-side table-generation path
(r5-chain/builder inputs) or equivalently the SD/concert-scene load
path, pursued statically or via console-UI state, never by forcing
DSP memory.


## 2026-11-20: SHARC Type 19a/7a `Id ⊕ Is` ISA bug fixed; full -20.04 dB fader-to-SPORT-TX audio proven (retracts 2026-10-10/12 "unrouted console" and "USTAT4 BTF-skip" conclusions)

### Root cause: SHARC Type 19a & Type 7a destination index XOR encoding (`Id ⊕ Is`)
In the ADSP-2136x/2137x/214xx SHARC Programming Reference Manual (PRM Table 10-1 p. 10-3, Type 7a p. 10-12, Type 19a p. 10-25), the 3-bit destination index field in `MODIFY` / `BITREV` instructions does **not** encode `Id` directly; it encodes **`Id ⊕ Is`** (`000` => `Id == Is`). Furthermore, per PRM p. 9-69 ("Circular Buffering"), `MODIFY` instructions perform modulo circular-buffer wrapping whenever `Ln != 0`, independent of `MODE1.CBUFEN`.

Prior to this fix, `sharc_core.cpp` decoded bits `[29:27]` of Type 19a (`MODIFY (Is, data32) -> Id`) as raw `Id` instead of `Is ^ ((ins >> 27) & 7)`. Because almost every `MODIFY(In, imm)` in `mixdsp_image_48k_2` has `Id == Is` (encoded as `000`), `MODIFY(I7, 3)` at `0x90379` in the channel strip loop wrote the modified pointer into **`I0`** (or `I8` for DAG2) instead of advancing `I7`!
- Consequently, `I7` remained stuck at the start of the `e0e32` pointer table (`0xE0E32`, holding `0x99152`) across the entire channel strip loop, and `I0` (`0x99252`, the biquad/dynamics state pointer) was overwritten by `I7 + 3 = 0xE0E35`.
- At the end of the channel strip (`0x9047e: DM(I3,M5)=R4` in SIMD after `0x9047c: I3=DM(M6,I7)`), `I3` loaded `DM[0xE0E32] = 0x99152` instead of `DM[0xE0E56] = 0x99A32` (CH1 post-fader output buffer), overwriting the raw input buffer instead of writing the post-fader channel output `0x99A32..0x99AEF`.

### Complete SHARC ISA & replay fixes implemented
1. **`Type 19a` (`sharc_core.cpp`)**: decoded `d = s ^ ((ins >> 27) & 7)`; passed `force_cbuf = true` to `post_mod()`; implemented `rev == 1` (`BITREV(Ia, data32)`) via 32-bit bit-reversal (`bitrev32(nv)`).
2. **`Type 7a` (`sharc_core.cpp`)**: decoded `d = s ^ ((ins >> 32) & 7)`; passed `force_cbuf = true` to `post_mod()`; removed erroneous SIMD `L_d == 0` double-increment on `MODIFY`.
3. **`Type 5a` & `Type 5b` (`sharc_core.cpp`)**:
   - `Type 5a` (`bit43=0`, `UREG = UREG` with parallel compute): latched `src_x` and `src_y` **before** running the compute unit (per PRM parallel move semantics); added full complementary register pair mapping in SIMD (`R0-15 <-> S0-15`, `PX1 <-> PX2`, `USTAT1 <-> USTAT2`, `USTAT3 <-> USTAT4`, `ASTATx <-> ASTATy`, `STKYx <-> STKYy`); evaluated condition codes independently on PEx and PEy (`cond_ok` / `cond_ok_y`).
   - `Type 5b` (`bit43=1`, `Dreg <-> CDreg` swap with parallel compute): implemented `Rx <-> Sy` swap after compute (both SISD and SIMD modes).
4. **`StatusCtx` (`sharc_core.h`)**: added `astaty` to `StatusCtx` push/pop (`Mode1Bit::ASTAT_STK`) alongside `astat`.
5. **Mix DSP float-format inter-DSP RX channels (`main.cpp` `cmd_dsp_replay`)**:
   - Disassembly of the Mix DSP RX fanout (`0x9030d..0x9032d`) and TX converter (`0x906e7..0x90741`) proved that the first 5 RX DMA blocks (`SP0A`, `SP0B`, `SP1A`, `SP1B`, `SP3A` = 40 channels: CH1..32 + Aux 1..8) convert Q31 fixed-point to float via `F1 = FLOAT R0 BY R5`, whereas the last 3 RX DMA blocks (`SP3B`, `SP2A`, `SP2B` = 24 channels: FX / inter-DSP returns) and TX `SP4A/4B` (`0x90736..0x90741`, FX sends) copy **raw IEEE-754 32-bit floats** directly without `FLOAT`/`FIX`.
   - Updated `cmd_dsp_replay` to feed IEEE-754 `float` bits on `cs == 0` for `SP2A`, `SP2B`, and `SP3B` (`n == 2 || (n == 3 && ch == 1)`), eliminating the `0xffd97aa7 (nan)` and `-1.0` (`0x80000000`) saturation during `--multitone` probes.

### Retractions (supersedes 2026-10-10 and 2026-10-12 conclusions)
- **Retracted: "TX converters BTF-skip every bus read because USTAT4.0 stays 0"**:
  - `0x902fb` (`BIT CLR ASTATx 0x40000`) and `0x902fc` (`BIT SET ASTATy 0x40000`) explicitly set **`ASTATx.BTF = 0` and `ASTATy.BTF = 1`** across the SIMD audio frame!
  - Therefore, `0x90713: IF TF PM(I15,M9) = R0` (after `0x90711: R0 = PM(I14,M8)`) is **not** a mute gate testing `USTAT4`; it is an intentional **PEy-only conditional load** (`S0 = PM(I15+1)`) that pairs with PEx's load (`R0 = PM(I14)`) to pack two independent pointer-table lookups (`I14` for PEx even channel, `I15+1` for PEy odd channel) into `[R0, S0]` for SIMD `CLIP` + `FIX` conversion!
- **Retracted: "Recorded console is unrouted in `rec_fader.txt` and `rec_minimal.txt`"**:
  - Both `rec_fader.txt` (factory boot + CH1 source=1, ST=1, ON=1, master UP, fader `0.75 -> 0.375`) and `rec_minimal.txt` (`analysis/minimal_routed.scn`, fader `0.75 -> 0.375` at `--mark-ms 59000`) **are completely routed**!
  - Note on `rec_minimal.txt` `--mark-ms`: the fader move (`0xC088E: 0x3F7FB649 -> 0x3DCBA69D`) in `rec_minimal.txt` was recorded at `t = 59.108 s` (`--mark-ms 59000`), whereas `--mark-ms 53500` placed both measurement windows before the fader move.
  - Note on Mix DSP bus addresses: `0xC17E4..0xC1A15` are Mix Buses 1..16 (`0xC19C4`/`0xC1A14` are Buses 13/14 and 15/16). Main L/R/M sums at `0x9051e..0x9056b` into circular buffer `0x99C6C` (length `0x50`), runs Main EQ/insert/dynamics at `0x90577..0x905b1` into pre-fader `0x99DE9` and post-fader **`0x99E29` (Main L) / `0x99E2A` (Main R)**, which `e0d39` routes directly to SPORT TX (`SP7B slot0/1`, `SP5B slot6/7`, `SP7A slot6/7`, `SP7B slot2/3`).

### Verified end-to-end audio & fader metrics (`tools/dsp_fader_regress.sh` PASS)
- **`rec_fader.txt` (`--mark-ms 70000`, 1 kHz `-12.04 dBFS` on `SP0A slot0`)**:
  - Target gain `0xC088E`: `0.998875 -> 0.0994389` (`-20.048 dB`); working gain `0xE0ED3`: `0.99887 -> 0.099439`.
  - Pre-fader strip `0x999E2`: `0.314603 -> 0.314603` (`0.00 dB`); post-fader Main sum `0x99C6C`: `0.222296 -> 0.022130` (`-20.04 dB`); Main L/R output `0x99E29`/`0x99E2A`: `0.222052 -> 0.022106` (`-20.04 dB`).
  - SPORT TX outputs: `SP7B slot0/1` (`-13.06 -> -33.10 dBFS`, **`-20.04 dB`**), `SP5B slot6/7`, `SP7A slot6/7`, `SP7B slot2/3` (`-13.07 -> -33.11 dBFS`, **`-20.04 dB`**); direct passthrough `SP6A slot0` stays `-13.05 dBFS` (`0.00 dB`).
- **`rec_minimal.txt` (`--mark-ms 59000`, 1 kHz `-12.04 dBFS` on `SP0A slot0`)**:
  - Post-fader send `SP5A slot0/1` (Bus 1/3) drops `-13.07 -> -33.11 dBFS` (**`-20.04 dB`**).
  - Main L/R + Matrix TX slots (`SP5B slot6/7`, `SP7A slot6/7`, `SP7B slot0..3`) drop `-3.53/-3.54 -> -23.56/-23.57 dBFS` (**`-20.04 dB`**).
  - Waveform harmonic analysis on `SP7B slot0` (2,400 samples W1 & W2): pure 1 kHz sine with `DC = 0.000000`, 2nd harmonic = `0.000000`, 3rd harmonic = `0.000000` (zero distortion).
- **64-channel `--multitone` routing verification (`in_k = 200*(k+1) Hz` at `-33.98 dBFS`)**:
  - Zero `NaN`s, zero clipping, linear superposition: `in0` (CH1, 200 Hz) drops `-20.0 dB` on Main L/R (`-32.0 -> -52.0 dBFS` in `rec_fader.txt`, `-22.5 -> -42.5 dBFS` in `rec_minimal.txt`), `in1` (CH2, 400 Hz) sits at `-62.1 dBFS` (`0.0 dB` delta), stereo FX returns `in40,42,44,46` (L) and `in41,43,45,47` (R) mix cleanly into Main L/R at `-34.0 dBFS` (`0.0 dB` delta), and `SP6A/6B slot0..7` carry `in0..in15` at `-32.0 dBFS`.
- **FX DSP (`cs=1`) replay (`./build/x32emu dsp-replay run4/rec_minimal.txt 1 --mark-ms 59000`)**:
  - Boots via SPI (`0.726 s`, `P1I = 0x063e00090e75`, reply `0x0000073e`), applies 48 runtime frames, services 15,984 P6I interrupts with `0` unsupported instructions, and outputs active processed stereo audio on `SP2A slot0/1` (`-3.19 dBFS`), `SP3A slot0..7` (`-5.47 dBFS`), `SP3B slot0..7` (`-3.19 dBFS`), `SP5A slot0/1` (`-15.05 dBFS`), and `SP7A slot0/1` (`-15.05 dBFS`).

## 2026-11-20: Surface & Expansion MCU buses (`Board #1..#12`) reverse-engineered and modelled in QEMU

### 1. UART3 (`0x5000C000`, AVIC IRQ 18) — Expansion / Converter / Card / AES50 bus (`Board #1..#6, #12`)
- **Driver**: `libs/hw/hw_converters.cpp`, `libs/hw/hw_clocking.cpp`, `libs/hw/hw_p16.cpp`; UART3 init at `0x801364fc`, ISR at `0x801361c0`, TX framing at `0x8013624c`, RX framing at `0x80136318`, board probe at `0x801363d4`.
- **Framing**: ASCII packets `'*' <id_char> <payload> '#'`.
- **Enumeration (`0x8013662c..0x80136700`)**: for full-size X32 (`model_id <= 1`), probes `(id=0..5 -> Board #1..#6)` and `(id=8 -> Board #12)` by sending `*<id>I#`.
- **Response parsing (`0x801363f4..0x801364dc`)**: strips `*` and `#`, checks byte 0 == `'0' + id`, lowercases the board name before `':'`, replaces `':'` with `' '`, appends the version string after `':'`, and calls `set_board_version(board_num, "<name> <ver>")` at `0x801313e4`.
- **Runtime clock check (`0x8012e900` / `0x8012e954`)**: sends `*8...#` and compares the reply against `"8YY"` (`0x8016064c`) / `"8Y"` (`0x80160650`).

### 2. UART2 (`0x43F94000`, AVIC IRQ 32) — Surface MCU bus (`Board #7..#11`)
- **Driver**: `surface/surface.cpp` (`0x80141b80..0x8014259c`), `app/surface/x32/surface_x32.cpp` (`0x801054f4..0x80105c6c`).
- **Framing**:
  - Start of frame: `0xFE`, followed by `(0x80 | board_id)` (`board_id` in `0..15`).
  - Body: `cmd`, `subcmd`, `payload[0..N-1]` (up to 63 bytes), with `0xFE` byte-stuffed as `0xFE 0xFF`.
  - End of frame: `0xFE`, followed by 7-bit checksum `chk = (0xFE - board_id - cmd - subcmd - N - sum(payload)) & 0x7F` (where `chk` has bit 7 == 0, distinguishing it from start-of-frame `0x80 | board_id` and escape `0xFF`).
- **Enumeration (`0x80105bb4..0x80105c04`)**:
  - Probes 5 surface MCUs via `0x801055f8(this, board_id, name)` -> `0x801054f4(this, board_id, subcmd=0, len=0, &resp)` -> `0x801423d4(this, board_id, cmd=0x42 ('B'), subcmd=0, payload=NULL, len=0)` and maps `board_id` through `0x8015d34c = [7, 8, 99, 99, 9, 10, 99, 99, 11]`:
    - `board_id = 0` (`"userctrl"`) -> **`Board #7`**
    - `board_id = 1` (`"chedit"`) -> **`Board #8`**
    - `board_id = 4` (`"fader_l"`) -> **`Board #9`**
    - `board_id = 5` (`"fader_m"`) -> **`Board #10`**
    - `board_id = 8` (`"fader_r"`) -> **`Board #11`**
  - When a reply frame with `cmd=0x42`, `subcmd=0x00` arrives, the RX callback `0x800fc344` (`0x800fc810`) copies up to 8 payload bytes `[board_id|0x80, rev_char, major, minor, ...]` to `[this+0x1b5..0x1bc]` and sets `[this+0x1b4] = 1`.
  - `0x80105638..0x801057b8` formats `"%s %c%d.%d"` (`name, rev_char, major, minor`), calls `set_board_version(board_num, str)`, and compares `(minor, major, rev_char, board_id|0x80)` against the 4-byte header at offset `0x28..0x2B` of `binary/<name>_<rev_char>.bin` in corefs (`userctrl_A.bin`: `[9, 1, 'A', 0x80]` -> `A1.9`; `chedit_A.bin`: `[8, 1, 'A', 0x81]` -> `A1.8`; `fader_l_A.bin`: `[9, 1, 'A', 0x84]` -> `A1.9`; `fader_m_A.bin`: `[9, 1, 'A', 0x85]` -> `A1.9`; `fader_r_A.bin`: `[9, 1, 'A', 0x88]` -> `A1.9`). When versions match, it sends boot-done `cmd=0x42, subcmd=0x02` and skips firmware reflashing.
- **QEMU implementation**: `emulator/qemu/patch_uart_boards.py` (wired into `emulator/qemu/build_qemu.sh`) implements the UART3 and UART2 board responders in `hw/char/imx_serial.c`; `emulator/tools/board_enum_regress.py` verifies all 14 boards (`Board #0..#13`) enumerate with zero `n/a` slots.

## 2026-11-20 (cont.): SHARC performance (~22x speedup), live Dual-SHARC co-simulation (`X32_DSP_SOCK`), and bidirectional UART2 surface I/O (`X32_SURFACE_SOCK`)

### 1. SHARC Engine 1:1 ISA Additions & ~22x Performance Optimization (`src/dsp/sharc_core.h/.cpp`, `CMakeLists.txt`)
- **Additional 1:1 ADSP-21371 ISA mechanics**:
  - `MODE1.TRUNC` (bit 16) honoured in `FIX` truncation vs nearest-even rounding.
  - 4 independent 80-bit multiplier accumulators `MrAcc` (`mrf`, `mrb`, `msf`, `msb`) with unified `RND` (`0x18..0x1F`) and 80-bit `SAT`.
  - Register-form `FEXT`/`FDEP` bitfield operations (`exec_fext_fdep` using `pos = bits[5:0]` and `len = bits[11:6]`).
  - Multi-wrap `post_mod()` circular addressing and `Type 15a` SIMD complementary `S`-register transfers.
- **Hot-loop & compiler optimizations**:
  - Switched non-MSVC Release builds in `CMakeLists.txt` to `-O3 -march=native` and linked `AudioToolbox` on macOS.
  - Templated `exec_inst<bool Trace>` and guarded trace formatting (`if constexpr (Trace)`) to eliminate per-cycle `snprintf`/`std::string` allocation.
  - O(1) `has_pending_interrupt()`, `collect_btf_stats`-gated `tst_sites`, Block-0 `DecodedInst` cache (`kDecodeBase = 0x80000 .. kDecodeEnd = 0x95556`), and zero-swap PEy templates (`compute_lane<PeY>`, `compute_imm_shift_lane<PeY>`).
  - Lazy page-coherent RAM PM/DM aliasing (`pm_page_valid` / `dm_page_aliased`) eliminating runtime byte repacking on DM writes.
  - Tight `run_cycles()` execution loop with exact `IDLE` fast-forward and pure spin-wait fast-forward (`0x1002`/`0x1084` excluded from non-pure IOP reads; checking `astat`, `flags`, `ustat`, `r`, `ireg`).
- **Measured speedups**:
  - `x32emu dsp-run ../firmware/X32_Firmware_4.13.update --member binary/mixdsp_image_48k_2 --steps 20000000 --sample-steps 5541 --rx-tone`: `8.675 s` (`2.32 MIPS`) -> `0.44 s real / 0.40 s user` (**`50.0 MIPS`** raw active compute, **21.7x** speedup), `unsupported=0`.
  - `sh tools/dsp_fader_regress.sh` (`585,251,580` steps = `2.200 s` DSP time): `>120 s` -> `8.43 s real / 8.33 s user` (**`70.3` effective MIPS**).
  - `sh tools/dsp_spiboot_regress.sh`: `1.65 s real / 1.46 s user` (Mix + FX SPI boot).
  - FX replay (`x32emu dsp-replay run4/rec_minimal.txt 1 --mark-ms 59000`): `3.10 s real / 3.00 s user` (**`132.6` effective MIPS**).

### 2. Live QEMU <-> Dual-SHARC Co-Simulation & CoreAudio (`X32_DSP_SOCK`, `src/dsp/dsp_server.cpp`)
- **QEMU side (`emulator/qemu/x32_dsp.h`, `x32_dsp.c`, `fsl_cspi.c`)**:
  - Added UNIX domain socket RPC (`X32_DSP_SOCK`: `x32_dsp_sock_enabled()`, `x32_dsp_sock_exchange(cs, tx_word, t_ns)`) on CSPI1 index 0 with 256-word TX batching and per-CS FSM sync on verify handshakes (`0x73E`) and READ frames.
  - Compensated macOS `QEMU_CLOCK_VIRTUAL` wall-clock skew by tracking blocked RPC wait time (`g_blocked_ns`) in `x32_dsp.c` and splitting stepping in `dsp_server.cpp` into Phase A (SPI boot timing `8190`/`27M`) and Phase B (clamped inter-frame delta during runtime).
- **Host side (`emulator/src/dsp/dsp_server.{h,cpp}`, `src/main.cpp` `dsp-server`)**:
  - Runs Mix SHARC (`cs=0`) and FX SHARC (`cs=1`) in lockstep with bidirectional inter-DSP IEEE-754 float SPORT fabric (`Mix SP4A/4B -> FX SP0A/0B` verified directly at FX `0x90198` `PM(I0,M3) => R9; F13=MAX(F9,F13); F9=ABS F9`, and `FX SP2A/3A/3B -> Mix SP2A/2B/3B`).
  - Supports Q31 sine tone injection (`--tone-ch`, `--tone-freq`, `--tone-amp`), rolling Main L/R `SP7B slot0/1` RMS dBFS telemetry (`--stats`), 48 kHz stereo PCM WAV capture (`--wav-out`), and real-time macOS CoreAudio `AudioQueue` output (`--audio-out coreaudio`).
- **Live proof (`tools/cosim_live_regress.py`)**:
  - QEMU booted to `Board #13` in `39.2 s`; live `CS0` (`12700` words) & `CS1` (`8070` words) returned `0000073e`, `mix_unsupported=0`, `fx_unsupported=0`; live `/meters/1` returned `meter1[0]=0.3147 max=1.0000`; `SP7B` Main L dropped `-3.51 dBFS -> -23.55 dBFS` (`delta=-20.04 dB`); captured `wav_frames=93341`.

### 3. Bidirectional UART2 Surface MCU Socket & Turnkey Console Launcher (`X32_SURFACE_SOCK`)
- **`emulator/qemu/patch_uart_boards.py`**: added `X32_SURFACE_SOCK` non-blocking UNIX socket listener (`qemu_set_fd_handler`) on UART2 (`0x43F94000`), injecting incoming surface bytes into `rx_fifo` (`imx_put_data`) and forwarding ARM -> Surface TX packets back while preserving built-in `cmd=0x42` version responders.
- **Verified live (`tools/surface_io_regress.py`)**:
  - Captured live ARM -> Surface TX (`3961 bytes, 144 frames`, cmds `['B', 'C', 'D', 'F', 'L', 'M', 'R']`).
  - Injected UART2 CH1 fader (`board_id=4`, `cmd=0x66`, `subcmd=0x00`, `0x0180`) -> moved `/ch/01/mix/fader` `0.7497556 -> 0.0938416`.
  - Injected UART2 CH1 Mute (`board_id=4`, `cmd=0x62`, `subcmd=0x80`, code `0x40`) -> toggled `/ch/01/mix/on` `1 -> 0`.
- **Console launcher (`emulator/tools/run_x32_console.sh`)**: launches `x32emu dsp-server` (`--audio-out coreaudio`) paired with patched QEMU (`X32_DSP_SOCK` + `X32_SURFACE_SOCK` + VNC + OSC).

## 2026-11-20 (cont.): Real-time JIT v2 (1.51x RT), CoreAudio I/O device selection, dynamic CSPI2 FPGA audio routing matrix, and native macOS `x32panel`

### 1. LLVM/Clang `.dylib` JIT v2 & Parallel 2-Thread Mix+FX + CoreAudio I/O (`sharc_jit.cpp`, `sharc_core.{h,cpp}`, `dsp_server.{h,cpp}`)
- **SHARC engine & JIT v2 correctness/speed fixes**:
  - Deferred `MODE2.IMDW` switch commit to instruction end (`imdw_pending` in `sharc_core.{h,cpp}`), fixing `FINAL_INIT` `0x90004` word-size transition without corrupting in-flight fetches.
  - Replaced `sync_all_ram_pm()` in `sharc_jit.cpp` / `main.cpp` with lazy `ensure_pm_valid` during BFS block compilation and cleared `dm_page_aliased` on full PM page eviction (`invalidate_pm_for_dm`).
  - Added exact ASTAT flag liveness (`compute_block_flag_liveness`, `compute_loop_body_flag_liveness`), `bool Flags` specialization in `sharc_ops_inl.h`, SISD/SIMD/`!imdw` loop/block specialization, inline `(DB)` branches, chunked translation units compiled in parallel via `posix_spawnp` + `waitpid` (`-O2 -march=native`), sparse `kChunkOf` dispatcher, and batched indirect-target recompile (`jit_is_leader`, `jit_miss_steps`).
  - Verified performance: Mix `+4.0s` replay `1.503x` real-time; FX `+4.0s` replay `5.29x` real-time; 2-thread Mix+FX `ParallelCoSimRunner` (`x32emu dsp-bench run4/rec_fader.txt --seconds 2.0`) **`1.51x` real-time** (`2.000s` audio in `1.321s` wall, `mix_unsupported=0 fx_unsupported=0`), zero `diff` vs `X32_NO_JIT=1` across `dsp_fader_regress.sh` (`-20.04 dB`).
- **CoreAudio I/O selection (`dsp_server.{h,cpp}`, `main.cpp`)**:
  - Added `--list-audio`, `--audio-in <coreaudio|none>`, `--audio-in-dev <name>`, `--audio-out <coreaudio|none>`, `--audio-out-dev <name>`, and `--audio-in-ch <1..32>` using CoreAudio HAL enumeration (`list_audio_devices()`, `find_audio_device_uid()`, `AudioQueue` input/output bound via `kAudioQueueProperty_CurrentDevice`) and real-time 48 kHz pacing.
  - Note: on this macOS host (`Darwin 24.6.0`), system `coreaudiod` was hung (`AudioQueueStart` and `/usr/bin/afplay` blocked in `HALC_ProxyObject::SetPropertyData -> mach_msg2_trap`), so live CoreAudio hardware playback could not run without a host audio daemon reset; `--list-audio` device enumeration and live 48 kHz WAV/meter/co-sim execution are verified.

### 2. Dynamic CSPI2 FPGA Routing Table -> SHARC SPORT Matrix (`x32_fpga.c`, `x32_dsp.c`, `dsp_server.cpp`)
- **CSPI2 alignment & protocol fixes (`emulator/qemu/x32_fpga.c`, `x32_dsp.c`)**:
  - Fixed two stateful bugs in `x32_fpga_bitstream_byte`: random bitstream payload bytes (`0x82 0x91`) no longer clear `configured=true` back to `false`, and random `0x26` bytes no longer drop out of `in_bitstream` mid-word.
  - Tracked exact 32-bit word boundary (`spi_byte_pos`), matched `[0x00000001, 0x0007xxxx, 0x00000000, val]` 4-word routing writes (`table_writes`), and forwarded them immediately over `X32_DSP_SOCK` via `x32_dsp_sock_fpga_route` (`cs=2`).
- **`FpgaMatrix` in `dsp_server.cpp` & live verification (`tools/fpga_route_live_regress.py`)**:
  - Updated `FpgaMatrix` (`dst_blk=0..3, ch=0..7 -> src_blk, src_ch` mapping Mix `SP0A/0B/1A/1B/3A`) on boot writes (`rc=184`) and live OSC `/config/routing/IN/1-8` switches: toggling `0 -> 1 -> 0` (Local 1-8 <-> Local 9-16) dropped Mix Main L & `/meters/1[0]` rms from `-3.51 dBFS` (`m=0.3147`) to `-200.00 dBFS` (`m=0.0001`, silenced) and recovered to `-3.51 dBFS` (`m=0.3147`).

### 3. Native macOS Physical Console UI (`x32panel`) over VNC + UART2 (`src/panel/*`)
- Built `x32panel` (`src/panel/surface_proto.{h,cpp}`, `vnc_client.{h,cpp}`, `macos_panel.mm`) rendering QEMU's 800x480 TFT VNC screen alongside 25 motorized faders (`'F'`/`'f'`), `'C'`/`'D'` scribble strips (`[color, a0, 46, 08, text...]`), illuminated `SEL`/`SOLO`/`MUTE` & layer/nav LEDs (`'L'`/`'b'`), 6-segment strip & 24-segment Main/Solo meters (`'M'`), bank layer switches, and screen encoders (`'e'`) over `X32_SURFACE_SOCK`.
- Integrated into `tools/run_x32_console.sh` (`--panel`/`--no-panel`, `--audio-in*`, `--audio-out*`, `--list-audio`) and verified live via `tools/panel_live_regress.py`: `x32panel --self-test` received `800x480` VNC (`non_black=320150`), UART2 `F/L/M/D` frames (`ch1_scribble=Ch01/KICK`), flipped CH1 Mute LED `0->1`, and updated live OSC `/ch/01/mix/fader` (`0.4995`) and `/ch/01/mix/on` (`0`).
