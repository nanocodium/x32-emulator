# Behringer X32 / Midas M32 Firmware — Full Teardown

**Scope:** music-tribe `.update` firmware containers (X32/M32 family), from container format to payload plaintext.
**Artifacts analysed:** official updates v1.03 (2012), v1.15 (2013), v2.02 (2014), v4.02, v4.13 (2024-04-15, latest).
**Result:** container fully decoded, per-member encryption fully reversed and verified byte-exact, all
versions decrypted 100% (55/55, 71/71, 173/173, 196/196, 197/197 members), repack/tamper proven.

Working directory: `D:\x32\` (firmware in `firmware\`, analysis in `analysis\`).

---

## 1. Executive summary

| Area | Finding |
|---|---|
| Container | "DCP" format: 128-byte header + 128-byte entries + 512-byte-block payloads |
| Integrity | Two salted **MD5** hashes per image + two per member — no signature, no certificate |
| Confidentiality | Per-member **rolling XTEA (4 rounds)**, key = `MD5(rev ‖ path ‖ seed)` — **broken here** |
| Key inputs | Revision string, member path, member start block, and the published seed — all in the image |
| Authenticity | **None.** The bootloader verifies MD5 integrity only; stock units boot third-party plaintext images |
| Cross-device | X32 and M32 4.13 updates are **byte-identical**; one image serves X32, X32C, X32P, X32Rack, X32Core, M32, M32C, M32R, TZ |
| Hardware | NXP i.MX253 (ARM926) + 2× ADI ADSP-2137x SHARC + FPGA (Spartan-3A or Lattice ECP5) + STM32-class surface MCUs |
| Tamperability | Modify any member, re-encrypt with the derived key, recompute MD5s → image verifies clean (demonstrated) |

---

## 2. Hardware architecture (from firmware evidence)

| Block | Part | Evidence |
|---|---|---|
| Main CPU | NXP/Freescale **i.MX253**, ARM926EJ-S, little-endian | `dcpapp.bin`: ARM exception vectors, i.MX25 peripheral addresses present: CCM `0x53F80000`, GPIO1 `0x53FCC000`, FEC `0x50038000`, CSPI1 `0x43FA0000`, AIPS1 `0x43F00000`; OpenX32 runs Linux on this part |
| Audio DSPs | 2× **ADSP-2137x SHARC** (mix + FX) | `binary/mixdsp_image_48k_2` / `binary/fxdsp_image_48k_2`; headers byte-identical to OpenX32's CCES-built `dsp1.ldr`; loaded over SPI |
| FPGA | Xilinx **Spartan-3A** or Lattice **ECP5** (second-sourced ~2020) | both bitstreams ship side-by-side: `fpga_image_48k_xilinx` (halfword-swapped sync `55 66 99 AA` at 0xC843) and `fpga_image_48k_lattice` ("Lattice Semiconductor Corporation Bitstream / Diamond (64-bit) 3.12.0.240.2") |
| Surface MCUs | **STM32F1-class Cortex-M3** boards | all `chedit*/fader*/core/rack/m32c/userctrl/mcu_ui` images: SP=`0x20004000`, reset=`0x080022xx` (Thumb), USART1 `0x40013800`, RCC `0x40021000`, GPIOA `0x40010800` |
| Storage | internal SD card (4 partitions) + USB host | OpenX32 issue #46: p1 bootloader 4 MB, p2 app 72 MB, p3 library 40 MB, p4 settings 4 MB; `dcpapp` strings: USB MSD, FAT, `.update` |
| Network | internal FEC Ethernet (10/100), OSC/UDP server | FEC registers in `dcpapp`; strings `osc-server`, `/xinfo`, `/info`, `xremote`, `dhcp` |

---

## 3. Container format ("DCP", by T. Zint / Music Group Services EU, 2012)

Little-endian throughout. Sizes are in bytes; offsets in 512-byte blocks.

### 3.1 Header (128 bytes)

| Offset | Size | Field |
|---|---|---|
| `0x00` | 88 | revision string (NUL padded), e.g. `4.13-0-g2e3bea4e` (git describe) |
| `0x58` | 4 | member count |
| `0x5C` | 4 | image size in 512-byte blocks |
| `0x60` | 16 | image MD5 |
| `0x70` | 16 | directory MD5 |

### 3.2 Member entry (128 bytes × count, starting at 0x80)

| Offset | Size | Field |
|---|---|---|
| `+0x00` | 88 | member path (NUL padded), e.g. `binary/dcpapp.bin` |
| `+0x58` | 4 | start block (× 512 = file offset) |
| `+0x5C` | 4 | plaintext size |
| `+0x60` | 16 | `MD5(first 512 plaintext bytes, zero-padded)` |
| `+0x70` | 16 | `MD5(whole plaintext)` |

### 3.3 Digest formulas (verified against 4.13 byte-for-byte)

```
directory = header ‖ entries, zero-padded to a 512-byte multiple
dir_md5   = MD5( directory with [0x60:0x70]=0 and [0x70:0x80]=MD5("DCP bootloader") )
img_md5   = MD5( " - designed by Thomas Zint - " ‖ image with [0x60:0x70] zeroed )
```

### 3.4 Payload

Members are stored **encrypted, zero-padded to the next 512-byte block**, sequentially at
`start_block * 512`. The last member ends exactly at EOF; the table closes to the byte.

---

## 4. The cipher (reversed)

### 4.1 Key derivation

```text
key16 = MD5( rev_string ‖ member_path ‖ " - designed by Thomas Zint - " )
k[0..3] = little-endian u32 words of key16
seed word = member's own start block number (the `$modf` variable the published 2012 compiler computes but never uses)
```

### 4.2 Rolling XTEA

Standard-shaped XTEA with a **rolling key** and a non-standard terminal constant:

```text
delta  = 0x9E3779B9      (standard XTEA delta)
rounds = 4
sum    = 4*delta         (counts down to 0)
F(x)   = ((x << 4) ^ (x >> 5)) + x
decrypt block (v0,v1):
    for 4 iterations:
        v1 -= F(v0) ^ (sum + k[(sum >> 11) & 3]) ;  sum -= delta
        v0 -= F(v1) ^ (sum + k[sum & 3])          ;  (implicit)
after each 64-bit pair:
    k[0] += byte3(start_block)   # MSB
    k[1] += byte2(start_block)
    k[2] += byte1(start_block)
    k[3] += byte0(start_block)   # LSB
```

Encryption is the mirror (sum 0 → 4·delta). The full 512-byte-aligned span is encrypted
(so inter-member padding decrypts to zeros); re-encryption is byte-exact for all 197 members.

### 4.3 Family relationship

The same author's later **WING** bootloader uses the same rolling-XTEA construction with
different parameters (delta `0x37B99E79`, rounds 2/9, step = other payload's size, key from
`MUSIC_Tribe_Brands_DE_GmbH-Thomas_Zint-NGC_PROJECT-<size>` strings; see summershrimp's
`wingfw-reverse-engineering.md`). The X32 is the 2012 ancestor of that design.

### 4.4 Why the "encryption" is not protection

Every KDF input is public or derivable from the image itself:
revision string (header), member path (entry), start block (entry), seed (published).
Anyone with the published compiler plus this algorithm can decrypt **and encrypt** any image.
The 4-round rolling key adds no meaningful security once the scheme is known (and the
known-zero padding even gives keystream at known offsets, exercising old-style attacks if the
keys were secret).

---

## 5. Component inventory — v4.13 (197 members, 7,829,504 bytes)

| Group | Count | Contents |
|---|---|---|
| `binary/` | 32 | main ARM app (1.49 MB), 2 SHARC DSP images, 2 FPGA bitstreams, 22 Cortex-M MCU images |
| `libs/libchan` | 76 | channel presets, ASCII (`#2.0# NN "name" ...` + OSC-style paths) |
| `libs/libfx` | 54 | effect presets (`type`, `source`, `par ...`) |
| `libs/libmon` | 6 | DP48 monitor presets (`#4.0#`) |
| `libs/librout` | 4 | routing presets (`/config/routing/...`) |
| `libs/*.idx` | 4 | plain-text index files listing the presets |
| `logo/` | 9 | BMP splash/logo images (e.g. `X32.bmp` 617×225×8 bpp) |
| `prefs/` | 11 | text config: `sysprefs` (IP/DHCP/clock/card), per-model `.init`, EQ/shortcut init |
| `styles/` | 1 | `ablesque.rsrc.z` — GUI resource bundle (36% of the image) |

### 5.1 Main application — `binary/dcpapp.bin` (1,491,840 B)

Raw ARM image at `0x80000000` with ARM exception vectors (not ELF). C++ codebase
(T. Zint era), strings expose the subsystem layout:

* **GUI**: `libs/gui/resources.cpp`, `rotarycontrol.cpp`, `fadercontrol.cpp`, `metercontrol.cpp`, `dyngraph.cpp`, `app/gui/channels/*`, `app/gui/utilities/*`
* **OSC server**: `osc-server`, `/xinfo`, `/info`, `xremote`, `xremotefb`, `/xremote` subscription model, `OSC_ERROR:*` diagnostics
* **Networking**: `dhcp`, `network`, IP/mask/gateway prefs, console-to-console and X32-Edit remoting
* **Storage**: FAT-ish USB MSD, `USBH:*` host stack traces, scene/snippet/show files, `.update` import, `Continue with Firmware Update ?`
* **Resources**: loads `styles/*.rsrc.z` (deflate) from internal storage or USB MSD; `Error decompressing resources`
* **Version**: contains `4.13` and `4.13-0-g2e3bea4e:release`, plus the bypass string `INTERNAL_DEVELOPMENT_VERSION_DO_NOT_DISTRIBUTE`
* **Audio control**: parameter descriptors (`enum`, `logf`, `linf`, `string`, `level ... dB`), DSP/FPGA/MCU boot loading over SPI

### 5.2 SHARC DSP images

`mixdsp_image_48k_2` (50,776 B) and `fxdsp_image_48k_2` (32,256 B) are ADI SPI boot streams
(lead-in zeros, block headers). The first 64 bytes are byte-identical to OpenX32's
`dsp1.ldr` built with CrossCore — confirming the load format and the ADSP-2137x family.
DSP1 runs the 40-channel mix engine; DSP2 the effects.

### 5.3 FPGA bitstreams

* `fpga_image_48k_xilinx` (514,672 B) — raw Spartan-3A configuration data; Xilinx sync
  `AA995566` present in halfword-swapped form (`55 66 99 AA`) at 0xC843.
* `fpga_image_48k_lattice` (582,673 B) — Lattice .bit file for ECP5, built with Diamond 3.12.

### 5.4 MCU images (Cortex-M)

22 images, 4–37 KB, each with a DCP MCU header:

| Offset | Field |
|---|---|
| `0x00` | initial SP (`0x20004000`) |
| `0x04` | reset vector, Thumb (`0x080022xx`) |
| `0x20` | image size (= file size) |
| `0x24` | build/checksum word |
| `0x28` | board ID: high byte = board, second byte = ASCII hw revision (`A/M/O/R/T/C/P`), low bytes = layout/type |

Observed board IDs: `0x80` core/rack/userctrl/m32c, `0x81` chedit (A/C/P/R), `0x83` mcu_ui,
`0x84` left faders (± Compact/Producer variants), `0x85` middle faders, `0x88` right faders.

### 5.5 Text formats

```
.chn : "#2.0# 60 \"BBM Bass\" 0 %0011111100110100 1" + /config, /delay, /preamp, /gate, /dyn, /eq...
.fx  : "#2.0# 78 \"Sound Stage\" 1 5 1" + type/source/par ...
.mon : "#4.0# 1 \"Empty\" 3 ..." + /config/dp48...
.rou : "#2.0# 2 \"AES50 A Inputs\" ..." + /config/routing/{IN,AES50A,AES50B,CARD}
.idx : newline-separated filenames
prefs/*.init, prefs/sysprefs : key/value text (bright, clock, ip/dhcp, ip/addr, card routing...)
```

### 5.6 Resource bundle — `styles/ablesque.rsrc.z`

```
u32 version = 1
u32 count   = 1462
u32         = 2829084   (compressed span / trailing-size related)
u32         = 24107712  (uncompressed size)
raw DEFLATE stream (zlib, wbits=-15) starting at 0x10
trailing u32 uncompressed size
```

Decompresses cleanly to **24,107,712 bytes** of GUI resources (images/fonts/layouts).

---

## 6. Version timeline

| Version | Date (rev string) | Members | Image | dcpapp | Resource file | Notes |
|---|---|---|---|---|---|---|
| 1.03 | 2012-07-11 | 55 | 16.4 MB | 807,216 | `ablesque.rsrc` 14.37 MB raw | first release, single console |
| 1.15 | 2013-07-26 | 71 | 18.0 MB | 965,584 | 15.37 MB raw | model matrix grows (logos, fader variants) |
| 2.02 | 2014-03-11 | 173 | 5.9 MB | 1,192,936 | `ablesque.rsrc.z` 2.81 MB deflate | resource compression, full preset library |
| 4.02 | 2018? | 196 | 7.2 MB | 1,476,208 | 2.81 MB deflate | current architecture |
| 4.13 | 2024-04-15 | 197 | 7.83 MB | 1,491,840 | 2.83 MB deflate | latest; M32 build byte-identical |

All five images decrypt with the **same** KDF/rounds/step rule (only the revision string and
block layout differ). The revision string is `git describe` output — releases are built from
tags; commit hashes are exposed (4.13 = `2e3bea4e`, 4.02 = `a9465b17`, 2.02 = `13c9fbe1afa1`,
1.15 = `6f5719c36d97`, 1.03 = `65997ed048df`).

---

## 7. Boot / update flow

1. On power-up the **DCP bootloader** (SD partition 1, 4 MB) scans USB / SD for
   `*.update` / `.UPDATE` (`.run` = execute from RAM without flashing).
2. It verifies the two header MD5s and each member's two MD5s, then **decrypts and writes**
   members to SD partition 2 (application) and partition 3 (libraries/styles).
   There is no signature check.
3. A build whose revision string equals
   `INTERNAL_DEVELOPMENT_VERSION_DO_NOT_DISTRIBUTE` is accepted as **plaintext**
   (documented in the published compiler and demonstrated by OpenX32's plaintext `.run`
   images booting on stock consoles).
4. `dcpapp.bin` then runs the console: boots the FPGA and the two SHARCs over SPI, updates
   the surface MCUs, loads GUI resources, starts the OSC server and the console control
   application. It can itself prompt "Continue with Firmware Update?" and reboot into the
   update path.
5. The same container/keys are used for **X32, X32 Compact, X32 Producer, X32 Rack, X32 Core,
   Midas M32/M32C/M32R and Turbosound TZ** — model selection is by `prefs/*.init` and
   `logo/*.bmp` members inside one shared image.

---

## 8. Security assessment

**Confidentiality — broken.** All key material is derivable from the image: revision string,
member path, start block and the published seed. Decryption of every historical release was
performed here in minutes. The 4-round rolling XTEA is cryptographically shallow even if keys
were secret.

**Integrity — MD5 only.** Four MD5 checks per member plus two per image; all recomputable
with public algorithms; no asymmetry, no signature. Verified: the tampered image
(`prefs/sysprefs`: `bright 80` → `bright 81`) re-encrypts and re-seals to 197/197 valid.

**Authenticity — none.** The bootloader accepts third-party images (OpenX32 proves this in
practice). Anyone who can place a file on USB or intercept a firmware download can install
arbitrary ARM, SHARC, FPGA or MCU code that passes every check — a firmware supply-chain /
social-engineering vector, gated only by physical or distribution-channel access.

**Attack surface.** Network: OSC/UDP remote control and X32-Edit protocol, DHCP; the update
path (USB + `.update`); the SPI links to DSPs/FPGA/MCUs; the resource loader (deflate, no
bounds on resource count/size beyond memory checks); MCU boot headers with weak integrity.
Not audited here: memory-safety of the ARM app or the OSC parser (a natural next step).

---

## 9. Tooling (in `D:\x32\analysis\`)

| File | Purpose |
|---|---|
| `dcp_tool.py` | `dump` / `verify` / `extract` / `tamper` a `.update` (decrypt and re-encrypt) |
| `dcp_decrypt.py` | batch decrypt+extract with MD5 verification |
| `parse_update.py`, `extract_update.py` | early container experiments (kept for reference) |
| `rollbrute.c` | the brute-forcer that recovered the key-evolution rule |
| `table_*.txt` | full member manifests per version |
| `dcpapp_strings.txt` | all strings from the ARM application |
| `decrypted_103/115/202/402/413/` | decrypted trees per version |

```powershell
python analysis\dcp_tool.py dump   firmware\X32_Firmware_4.13.update
python analysis\dcp_tool.py extract firmware\X32_Firmware_4.13.update analysis\out
python analysis\dcp_tool.py tamper firmware\X32_Firmware_4.13.update prefs\sysprefs "bright 80" "bright 81" out.update
```

---

## 10. Artifact hashes

| File | Size | MD5 | SHA-256 |
|---|---|---|---|
| X32_Firmware_1.03.update | 16,445,952 | bf5ef8e378001c2dc013c4f432e2d348 | 690b9549…c30505 |
| X32_Firmware_1.15.update | 18,019,840 | 5e328c5dd897a0dc9f24549c4d0c20b0 | c1d571b8…27bd304b |
| dcp_corefs_2.02.update | 5,889,536 | 1433e42677c766a7f3557ec63c19b244 | ff889752…c57f89fe26 |
| dcp_corefs_release-4.02.update | 7,204,352 | 2271eb70cc2512039a25f4c9ab340aab | 399d4b69…cc88450b |
| X32_Firmware_4.13.update | 7,829,504 | d246a27b79e439bf8db13b903d2b7218 | e5ba33be…d3b9d1aa |
| M32_Firmware_4.13.update | 7,829,504 | d246a27b79e439bf8db13b903d2b7218 | (byte-identical) |
| decrypted dcpapp.bin | 1,491,840 | 59139f931f500407c0a0e2ad80143437 | b87c1dd6…471e6860 |
| decompressed ablesque.rsrc | 24,107,712 | 43474101d96139cea1c153c93079fc1c | 6d5c060d…1f1eae13 |

---

## 11. Open questions / next steps

* Deep disassembly of `dcpapp.bin` (ARM926): OSC parser memory-safety, USB/FAT paths, update trigger.
* Exact MCU part numbers (STM32F1 vs clone) and the meaning of the `0x24` build word.
* Full decode of the 24 MB GUI resource bundle (fonts/layouts) and DP48 monitor protocol.
* DSP algorithm extraction (`mixdsp`/`fxdsp` are plaintext SHARC code once loaded).
* Whether the 4 MB bootloader partition on SD can be dumped via firmware-only means.
